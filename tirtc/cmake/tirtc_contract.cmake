# Checks the build against the contract of the TiRTC archive.
#
# A prebuilt archive links against the application's FreeRTOS, C library and
# lwIP. A wrong setting still links, then fails at run time (a different
# StaticSemaphore_t, errno or FILE between newlib and picolibc, PSRAM buffers
# on a board without PSRAM). The contract records what the archive was built
# with; this file refuses a build that does not match.
#
# Settings the application can change are collected and reported together as
# sdkconfig lines. Everything else stops the build at once.

function(_tirtc_config_line symbol value out)
    if(value STREQUAL "y")
        set(${out} "${symbol}=y" PARENT_SCOPE)
    elseif(value STREQUAL "n" OR value STREQUAL "")
        set(${out} "# ${symbol} is not set" PARENT_SCOPE)
    else()
        set(${out} "${symbol}=${value}" PARENT_SCOPE)
    endif()
endfunction()

# Appends to the list named by <fixes> each symbol of the contract table whose
# value differs from this build.
function(_tirtc_check_table contract table out_list)
    string(JSON count ERROR_VARIABLE missing LENGTH "${contract}" ${table})
    if(missing OR count EQUAL 0)
        return()
    endif()
    set(found "${${out_list}}")
    math(EXPR last "${count} - 1")
    foreach(index RANGE ${last})
        string(JSON symbol MEMBER "${contract}" ${table} ${index})
        string(JSON expected GET "${contract}" ${table} ${symbol})
        if(NOT "${${symbol}}" STREQUAL "${expected}")
            _tirtc_config_line(${symbol} "${expected}" line)
            list(APPEND found "${line}")
        endif()
    endforeach()
    set(${out_list} "${found}" PARENT_SCOPE)
endfunction()

# Sets TIRTC_SDK_SSL_SUPPORT (0 or 1) and the ABI sizes TIRTC_ABI_<FIELD> in the
# caller's scope.
function(tirtc_check_contract contract library include_dir line_entry)
    string(JSON sdk_version GET "${contract}" sdk_version)
    set(who "TiRTC ${sdk_version} for ${IDF_TARGET}")

    string(JSON target GET "${contract}" target)
    if(NOT target STREQUAL IDF_TARGET)
        message(FATAL_ERROR "${who}: the selected archive is built for ${target}.")
    endif()

    # The archive and the headers this component ships belong together.
    string(JSON header_count ERROR_VARIABLE no_headers LENGTH "${contract}" headers)
    if(NOT no_headers)
        math(EXPR last "${header_count} - 1")
        foreach(index RANGE ${last})
            string(JSON header MEMBER "${contract}" headers ${index})
            string(JSON expected GET "${contract}" headers "${header}")
            file(SHA256 "${include_dir}/tirtc/${header}" actual)
            if(NOT actual STREQUAL expected)
                message(FATAL_ERROR "${who}: include/tirtc/${header} is not the header of this archive.")
            endif()
        endforeach()
    endif()

    # ESP-IDF version. The line is matched by selection; a patch release the
    # package was not checked on is allowed, with a warning. The toolchain and
    # the type sizes below are what decide binary compatibility.
    set(idf_version "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}")
    string(JSON checked GET "${line_entry}" idf_versions)
    string(JSON checked_count LENGTH "${checked}")
    set(known FALSE)
    set(checked_list "")
    math(EXPR last "${checked_count} - 1")
    foreach(index RANGE ${last})
        string(JSON version GET "${checked}" ${index})
        list(APPEND checked_list "${version}")
        if(idf_version VERSION_EQUAL version)
            set(known TRUE)
        endif()
    endforeach()
    if(NOT known)
        string(REPLACE ";" ", " checked_list "${checked_list}")
        message(WARNING "${who} was checked on ESP-IDF ${checked_list}; this is ESP-IDF ${idf_version}.")
    endif()

    string(JSON compiler GET "${contract}" compiler_version)
    string(JSON toolchain GET "${contract}" toolchain_release)
    execute_process(COMMAND "${CMAKE_C_COMPILER}" --version
        OUTPUT_VARIABLE banner COMMAND_ERROR_IS_FATAL ANY)
    string(FIND "${banner}" "${toolchain}" toolchain_found)
    if(NOT CMAKE_C_COMPILER_VERSION VERSION_EQUAL compiler OR toolchain_found LESS 0)
        message(FATAL_ERROR "${who} is built with GCC ${compiler} (${toolchain}); "
            "this ESP-IDF uses GCC ${CMAKE_C_COMPILER_VERSION}. Install the toolchain of ESP-IDF ${idf_version} "
            "with ./install.sh, or use the ESP-IDF version the package was built for.")
    endif()

    # Application settings the archive depends on.
    set(fixes "")
    foreach(table IN ITEMS libc_config memory_config atomic_config)
        _tirtc_check_table("${contract}" ${table} fixes)
    endforeach()

    execute_process(COMMAND "${CMAKE_NM}" -A "${library}"
        OUTPUT_VARIABLE symbols COMMAND_ERROR_IS_FATAL ANY)
    string(JSON crypto_mode ERROR_VARIABLE no_mode GET "${contract}" crypto_mode)
    if(crypto_mode STREQUAL "bundled")
        # The archive carries its own crypto under its own prefix and must not
        # reach ESP-IDF's Mbed TLS, whose configuration this build does not pin.
        if(symbols MATCHES "[ \t]U (mbedtls|psa)_[A-Za-z0-9_]+")
            message(FATAL_ERROR "${who}: the archive is declared self-contained but calls ${CMAKE_MATCH_0}.")
        endif()
    elseif(crypto_mode STREQUAL "required")
        _tirtc_check_table("${contract}" crypto_config fixes)
    else()
        message(FATAL_ERROR "${who}: unknown crypto_mode '${crypto_mode}' in the contract.")
    endif()

    if(NOT CONFIG_FREERTOS_HZ EQUAL 1000)
        list(APPEND fixes "CONFIG_FREERTOS_HZ=1000")
    endif()
    foreach(symbol IN ITEMS CONFIG_FREERTOS_USE_TRACE_FACILITY CONFIG_FREERTOS_USE_STATS_FORMATTING_FUNCTIONS
                            CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS)
        if(${symbol})
            list(APPEND fixes "# ${symbol} is not set")
        endif()
    endforeach()

    if(fixes)
        list(REMOVE_DUPLICATES fixes)
        string(REPLACE ";" "\n  " fixes "${fixes}")
        message(FATAL_ERROR "${who} on ESP-IDF ${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR} needs these settings. "
            "Add them to the project's sdkconfig.defaults, delete sdkconfig and build again "
            "(or set them in idf.py menuconfig):\n  ${fixes}\n")
    endif()

    # HTTP transport of the archive. "none": the SDK takes http:// service
    # addresses only; an https:// address returns TIRTC_E_INVALID_PARAMETER.
    string(JSON backend GET "${contract}" http_tls_backend)
    if(backend STREQUAL "none")
        if(NOT symbols MATCHES "httpclt\\.o:" OR symbols MATCHES "httpclt\\.o:[^\n]* U mbedtls_ssl_")
            message(FATAL_ERROR "${who}: the archive's HTTP client does not match the contract (HTTP only).")
        endif()
        set(TIRTC_SDK_SSL_SUPPORT 0 PARENT_SCOPE)
    elseif(backend STREQUAL "mbedtls")
        foreach(function IN ITEMS handshake setup read write)
            if(NOT symbols MATCHES "httpclt\\.o:[^\n]* U mbedtls_ssl_${function}([\r\n]|$)")
                message(FATAL_ERROR "${who}: the contract declares HTTPS, the archive has no mbedtls_ssl_${function}.")
            endif()
        endforeach()
        set(TIRTC_SDK_SSL_SUPPORT 1 PARENT_SCOPE)
    else()
        message(FATAL_ERROR "${who}: unknown http_tls_backend '${backend}' in the contract.")
    endif()

    # ESP32-S3: s32c1i is not atomic when its operand is in PSRAM. The contract
    # states how many the archive has, so a swapped archive fails and a known
    # risk stays visible.
    if(CONFIG_IDF_TARGET_ESP32S3)
        string(JSON expected_atomics ERROR_VARIABLE undeclared GET "${contract}" hardware_atomics)
        if(undeclared)
            set(expected_atomics 0)
        endif()
        execute_process(COMMAND "${CMAKE_OBJDUMP}" -d "${library}"
            OUTPUT_VARIABLE instructions COMMAND_ERROR_IS_FATAL ANY)
        string(REGEX MATCHALL "[ \t]s32c1i[ \t]" hits "${instructions}")
        list(LENGTH hits actual_atomics)
        if(NOT actual_atomics EQUAL expected_atomics)
            message(FATAL_ERROR "${who}: the archive has ${actual_atomics} s32c1i instructions; "
                "its contract declares ${expected_atomics}.")
        endif()
        if(actual_atomics GREATER 0 AND CONFIG_SPIRAM)
            message(WARNING "${who}: the archive has ${actual_atomics} s32c1i hardware atomics, "
                "which are not atomic on data in PSRAM. The official package is used as published.")
        endif()
    endif()

    foreach(field IN ITEMS static_semaphore static_task tick time semaphore_alignment)
        string(JSON size GET "${contract}" abi ${field})
        string(TOUPPER "${field}" upper)
        set(TIRTC_ABI_${upper} ${size} PARENT_SCOPE)
    endforeach()
    set(TIRTC_HAS_THREAD_CREATE FALSE PARENT_SCOPE)
    if(symbols MATCHES "[ \t]T freertos_ThreadCreateWithStackSize([\r\n]|$)")
        set(TIRTC_HAS_THREAD_CREATE TRUE PARENT_SCOPE)
    endif()
endfunction()
