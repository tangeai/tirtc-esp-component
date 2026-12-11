cmake_minimum_required(VERSION 3.22)

# The TiRTC library differs by ESP-IDF version, and so do a few settings it
# needs. Those are in sdkconfig.defaults.idf<version>[.<chip>], read after
# sdkconfig.defaults[.<chip>].
include($ENV{IDF_PATH}/tools/cmake/version.cmake)
set(idf_defaults "sdkconfig.defaults.idf${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}")
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/${idf_defaults}")
    if(NOT SDKCONFIG_DEFAULTS)
        if(DEFINED ENV{SDKCONFIG_DEFAULTS})
            set(SDKCONFIG_DEFAULTS "$ENV{SDKCONFIG_DEFAULTS}")
        else()
            set(SDKCONFIG_DEFAULTS "sdkconfig.defaults")
        endif()
    endif()
    list(APPEND SDKCONFIG_DEFAULTS "${idf_defaults}")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(xiaotai_bind_and_echo)
