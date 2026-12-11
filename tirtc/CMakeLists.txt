# TiRTC SDK as an ESP-IDF component.
#
# The official TiRTC archive (libTiRTC.a) is used as published. This file picks
# the archive for the active chip and ESP-IDF line, checks the build against the
# archive's contract and links it. See README.md.

set(srcs "src/tirtc_abi_check.c")
if(CONFIG_TIRTC_RTC_THREAD_MIN_STACK_SIZE GREATER 0)
    list(APPEND srcs "src/tirtc_stack_policy.c")
endif()

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "include"
                       REQUIRES freertos esp_system esp_timer heap lwip mbedtls pthread)

if(CMAKE_BUILD_EARLY_EXPANSION)
    return()
endif()

include("${CMAKE_CURRENT_LIST_DIR}/cmake/tirtc_package.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/cmake/tirtc_contract.cmake")

idf_build_get_property(build_dir BUILD_DIR)
tirtc_resolve_package("${CMAKE_CURRENT_LIST_DIR}" "${build_dir}")
tirtc_check_contract("${TIRTC_CONTRACT}" "${TIRTC_LIBRARY}" "${CMAKE_CURRENT_LIST_DIR}/include" "${TIRTC_LINE_ENTRY}")
message(STATUS "TiRTC ${TIRTC_SDK_VERSION}: ${TIRTC_PACKAGE_KEY}, ESP-IDF ${TIRTC_LINE} line, ${TIRTC_LIBRARY_SOURCE} archive")

# TIRTC_SDK_SSL_SUPPORT: 1 when the SDK accepts https:// service addresses.
target_compile_definitions(${COMPONENT_LIB} PUBLIC TIRTC_SDK_SSL_SUPPORT=${TIRTC_SDK_SSL_SUPPORT})
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    TIRTC_ABI_STATIC_SEMAPHORE=${TIRTC_ABI_STATIC_SEMAPHORE}
    TIRTC_ABI_STATIC_TASK=${TIRTC_ABI_STATIC_TASK}
    TIRTC_ABI_TICK=${TIRTC_ABI_TICK}
    TIRTC_ABI_TIME=${TIRTC_ABI_TIME}
    TIRTC_ABI_SEMAPHORE_ALIGNMENT=${TIRTC_ABI_SEMAPHORE_ALIGNMENT})

set(prebuilt ${COMPONENT_NAME}_libtirtc)
add_prebuilt_library(${prebuilt} "${TIRTC_LIBRARY}"
                     REQUIRES freertos esp_system esp_timer heap lwip mbedtls pthread)
target_link_libraries(${COMPONENT_LIB} INTERFACE ${prebuilt})

if(CONFIG_TIRTC_RTC_THREAD_MIN_STACK_SIZE GREATER 0)
    if(NOT TIRTC_HAS_THREAD_CREATE)
        message(FATAL_ERROR "CONFIG_TIRTC_RTC_THREAD_MIN_STACK_SIZE: this TiRTC archive has no "
            "freertos_ThreadCreateWithStackSize; set the option to 0.")
    endif()
    # The wrapper is only referenced from libTiRTC.a, which links after this
    # component; -u keeps the linker from skipping it.
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=freertos_ThreadCreateWithStackSize"
                                                   "-u __wrap_freertos_ThreadCreateWithStackSize")
endif()
