# Finds the official TiRTC archive (libTiRTC.a) for the active chip and ESP-IDF line.
#
# packages.json names one package per ESP-IDF line (major.minor) and chip. The
# archive is taken from the first place that has it:
#
#   1. bundled:  <component>/lib/<line>/<target>/libTiRTC.a  (the repository's tools/stage_libs.py puts it there)
#   2. local:    $TIRTC_SDK_PACKAGE_DIR/<package>/lib/libTiRTC.a, or $TIRTC_SDK_PACKAGE_DIR/<package>.tgz
#   3. cache:    $TIRTC_SDK_CACHE_DIR/<package>/lib/libTiRTC.a (default: <build>/tirtc_sdk)
#   4. download: the official release server, only for packages whose origin is "official",
#                unless TIRTC_SDK_OFFLINE is set. The .tgz is checked against its SHA-256.
#
# Whatever the source, the archive must have the SHA-256 its contract records.
# TIRTC_SDK_PACKAGE_DIR, TIRTC_SDK_CACHE_DIR and TIRTC_SDK_OFFLINE are read from
# the CMake cache first (idf.py -DTIRTC_SDK_PACKAGE_DIR=...) and then from the environment.

function(_tirtc_setting name out)
    if(DEFINED ${name} AND NOT "${${name}}" STREQUAL "")
        set(${out} "${${name}}" PARENT_SCOPE)
    elseif(DEFINED ENV{${name}} AND NOT "$ENV{${name}}" STREQUAL "")
        set(${out} "$ENV{${name}}" PARENT_SCOPE)
    else()
        set(${out} "" PARENT_SCOPE)
    endif()
endfunction()

function(_tirtc_json_keys json out)
    string(JSON count LENGTH "${json}")
    set(keys "")
    if(count GREATER 0)
        math(EXPR last "${count} - 1")
        foreach(index RANGE ${last})
            string(JSON key MEMBER "${json}" ${index})
            list(APPEND keys "${key}")
        endforeach()
    endif()
    string(REPLACE ";" ", " keys "${keys}")
    set(${out} "${keys}" PARENT_SCOPE)
endfunction()

# A line may hold several packages for one chip, e.g. ESP32-P4 v1.x and v3.x.
# An entry's "target" names its chip (default: its key) and "when" lists the
# sdkconfig values it is built for ("y": set, "n": not set). Exactly one entry
# must fit the project. Sets <out_key> and <out_entry>.
function(_tirtc_select_package packages out_key out_entry)
    string(JSON count LENGTH "${packages}")
    math(EXPR last "${count} - 1")
    set(chips "")
    set(fitting "")
    set(others "")
    foreach(index RANGE ${last})
        string(JSON key MEMBER "${packages}" ${index})
        string(JSON entry GET "${packages}" "${key}")
        string(JSON chip ERROR_VARIABLE no_chip GET "${entry}" target)
        if(no_chip)
            set(chip "${key}")
        endif()
        list(APPEND chips "${chip}")
        if(NOT chip STREQUAL IDF_TARGET)
            continue()
        endif()
        set(fits TRUE)
        set(needs "")
        string(JSON when ERROR_VARIABLE no_when GET "${entry}" when)
        if(NOT no_when)
            string(JSON conditions LENGTH "${when}")
            math(EXPR condition_last "${conditions} - 1")
            foreach(condition RANGE ${condition_last})
                string(JSON symbol MEMBER "${when}" ${condition})
                string(JSON wanted GET "${when}" "${symbol}")
                set(value "${${symbol}}")
                if(wanted STREQUAL "y")
                    list(APPEND needs "${symbol}=y")
                    if(NOT value)
                        set(fits FALSE)
                    endif()
                else()
                    list(APPEND needs "${symbol} not set")
                    if(value)
                        set(fits FALSE)
                    endif()
                endif()
            endforeach()
        endif()
        if(fits)
            list(APPEND fitting "${key}")
            set(found_entry "${entry}")
        else()
            string(REPLACE ";" ", " needs "${needs}")
            list(APPEND others "${key} (${needs})")
        endif()
    endforeach()

    list(LENGTH fitting n)
    if(n EQUAL 1)
        set(${out_key} "${fitting}" PARENT_SCOPE)
        set(${out_entry} "${found_entry}" PARENT_SCOPE)
        return()
    endif()
    list(REMOVE_DUPLICATES chips)
    string(REPLACE ";" ", " chips "${chips}")
    if(n GREATER 1)
        message(FATAL_ERROR "TiRTC: packages.json has more than one package for this ${IDF_TARGET} project: ${fitting}.")
    elseif(others STREQUAL "")
        message(FATAL_ERROR "TiRTC ${TIRTC_SDK_VERSION_FOR_MESSAGES} has no package for ${IDF_TARGET} on "
            "ESP-IDF ${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}. Chips with a package on this line: ${chips}.")
    else()
        string(REPLACE ";" "\n  " others "${others}")
        message(FATAL_ERROR "TiRTC: no ${IDF_TARGET} package fits this project's configuration. "
            "The packages for ${IDF_TARGET} need:\n  ${others}")
    endif()
endfunction()

# Unpacks <archive> (one top-level directory named <name>) into <destination>/<name>.
function(_tirtc_unpack archive name destination)
    set(staging "${destination}/.unpack-${name}")
    file(REMOVE_RECURSE "${staging}")
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${staging}")
    file(GLOB top RELATIVE "${staging}" "${staging}/*")
    if(NOT top STREQUAL name)
        file(REMOVE_RECURSE "${staging}")
        message(FATAL_ERROR "TiRTC: ${archive} should hold one directory ${name}; it holds: ${top}")
    endif()
    file(REMOVE_RECURSE "${destination}/${name}")
    file(RENAME "${staging}/${name}" "${destination}/${name}")
    file(REMOVE_RECURSE "${staging}")
endfunction()

# Sets in the caller's scope:
#   TIRTC_LINE            ESP-IDF line, e.g. 6.1
#   TIRTC_LINE_ENTRY      the line's JSON object from packages.json
#   TIRTC_PACKAGE_KEY     the package's key in packages.json, e.g. esp32p4_rev1
#   TIRTC_CONTRACT        the contract JSON text
#   TIRTC_LIBRARY         absolute path of libTiRTC.a
#   TIRTC_LIBRARY_SOURCE  bundled | local | cache | download
function(tirtc_resolve_package component_dir build_dir)
    file(READ "${component_dir}/packages.json" catalogue)
    string(JSON sdk_version GET "${catalogue}" sdk_version)
    string(JSON lines GET "${catalogue}" lines)
    set(line "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}")

    string(JSON line_entry ERROR_VARIABLE missing GET "${lines}" "${line}")
    if(missing)
        _tirtc_json_keys("${lines}" known)
        message(FATAL_ERROR "TiRTC ${sdk_version} has no package for ESP-IDF ${line}. "
            "Supported ESP-IDF lines: ${known}.")
    endif()
    string(JSON packages GET "${line_entry}" packages)
    set(TIRTC_SDK_VERSION_FOR_MESSAGES "${sdk_version}")
    _tirtc_select_package("${packages}" key entry)

    string(JSON path GET "${entry}" path)
    string(JSON tgz_sha256 GET "${entry}" sha256)
    string(JSON contract_file GET "${entry}" contract)
    # "official": on the TiRTC release server; "local-build": not published there.
    string(JSON origin ERROR_VARIABLE no_origin GET "${entry}" origin)
    if(no_origin)
        string(JSON origin ERROR_VARIABLE no_origin GET "${line_entry}" origin)
    endif()
    if(no_origin)
        set(origin "official")
    endif()
    string(JSON release GET "${catalogue}" release)
    string(REGEX REPLACE "^.*/" "" name "${path}")

    file(READ "${component_dir}/${contract_file}" contract)
    string(JSON lib_sha256 GET "${contract}" sha256)

    _tirtc_setting(TIRTC_SDK_PACKAGE_DIR package_dir)
    _tirtc_setting(TIRTC_SDK_CACHE_DIR cache_dir)
    _tirtc_setting(TIRTC_SDK_OFFLINE offline)
    if(cache_dir STREQUAL "")
        set(cache_dir "${build_dir}/tirtc_sdk")
    endif()

    set(library "")
    set(source "")
    set(bundled "${component_dir}/lib/${line}/${key}/libTiRTC.a")
    if(EXISTS "${bundled}")
        set(library "${bundled}")
        set(source "bundled")
    elseif(NOT package_dir STREQUAL "" AND EXISTS "${package_dir}/${name}/lib/libTiRTC.a")
        set(library "${package_dir}/${name}/lib/libTiRTC.a")
        set(source "local")
    elseif(NOT package_dir STREQUAL "" AND EXISTS "${package_dir}/${name}.tgz")
        file(SHA256 "${package_dir}/${name}.tgz" actual)
        if(NOT actual STREQUAL tgz_sha256)
            message(FATAL_ERROR "TiRTC: ${package_dir}/${name}.tgz has SHA-256 ${actual}; expected ${tgz_sha256}.")
        endif()
        file(MAKE_DIRECTORY "${cache_dir}")
        _tirtc_unpack("${package_dir}/${name}.tgz" "${name}" "${cache_dir}")
        set(library "${cache_dir}/${name}/lib/libTiRTC.a")
        set(source "local")
    elseif(EXISTS "${cache_dir}/${name}/lib/libTiRTC.a")
        set(library "${cache_dir}/${name}/lib/libTiRTC.a")
        set(source "cache")
    elseif(origin STREQUAL "official" AND NOT offline)
        set(url "${release}/${path}/${name}.tgz")
        set(archive "${cache_dir}/${name}.tgz")
        file(MAKE_DIRECTORY "${cache_dir}")
        message(STATUS "TiRTC: downloading ${url}")
        file(DOWNLOAD "${url}" "${archive}" TLS_VERIFY ON STATUS status
            EXPECTED_HASH SHA256=${tgz_sha256})
        list(GET status 0 code)
        if(NOT code EQUAL 0)
            file(REMOVE "${archive}")
            list(GET status 1 reason)
            message(FATAL_ERROR "TiRTC: download failed (${reason}).\n"
                "  URL:     ${url}\n"
                "  SHA-256: ${tgz_sha256}\n"
                "Download it yourself, then build with TIRTC_SDK_PACKAGE_DIR=<folder holding ${name}.tgz>.")
        endif()
        _tirtc_unpack("${archive}" "${name}" "${cache_dir}")
        file(REMOVE "${archive}")
        set(library "${cache_dir}/${name}/lib/libTiRTC.a")
        set(source "download")
    else()
        if(origin STREQUAL "official")
            set(how "  URL:     ${release}/${path}/${name}.tgz\n")
            set(why "TIRTC_SDK_OFFLINE is set")
        else()
            set(how "")
            set(why "this package is not on the TiRTC release server yet")
        endif()
        message(FATAL_ERROR "TiRTC: no ${IDF_TARGET} archive for ESP-IDF ${line} in this component, and ${why}.\n"
            "  Package: ${name}.tgz\n${how}"
            "  SHA-256: ${tgz_sha256}\n"
            "Build with TIRTC_SDK_PACKAGE_DIR=<folder holding ${name}.tgz or its unpacked directory>.")
    endif()

    if(NOT EXISTS "${library}")
        message(FATAL_ERROR "TiRTC: ${name} has no lib/libTiRTC.a (source: ${source}).")
    endif()
    file(SHA256 "${library}" actual)
    if(NOT actual STREQUAL lib_sha256)
        message(FATAL_ERROR "TiRTC: ${library} is not the archive of ${contract_file} "
            "(SHA-256 ${actual}, expected ${lib_sha256}).")
    endif()

    set(TIRTC_LINE "${line}" PARENT_SCOPE)
    set(TIRTC_LINE_ENTRY "${line_entry}" PARENT_SCOPE)
    set(TIRTC_SDK_VERSION "${sdk_version}" PARENT_SCOPE)
    set(TIRTC_PACKAGE_NAME "${name}" PARENT_SCOPE)
    set(TIRTC_PACKAGE_KEY "${key}" PARENT_SCOPE)
    set(TIRTC_CONTRACT "${contract}" PARENT_SCOPE)
    set(TIRTC_LIBRARY "${library}" PARENT_SCOPE)
    set(TIRTC_LIBRARY_SOURCE "${source}" PARENT_SCOPE)
endfunction()
