/*
 * Minimum stack of the SDK's connection worker ("rtc_thread").
 *
 * The SDK creates its worker through freertos_ThreadCreateWithStackSize(). On
 * ESP32-S3 with PSRAM, a device-to-device call runs signalling, transport and
 * media on that worker together, which needs more than the archive's default
 * stack. The build links this file and wraps the function when
 * CONFIG_TIRTC_RTC_THREAD_MIN_STACK_SIZE is above 0; other threads keep the
 * size the SDK asks for.
 */
#include <string.h>
#include "esp_log.h"
#include "sdkconfig.h"

typedef void (*tirtc_thread_routine_t)(void *arg);

int __real_freertos_ThreadCreateWithStackSize(void *thread_handle, tirtc_thread_routine_t routine, void *arg,
                                              int stack_size, const char *name);

int __wrap_freertos_ThreadCreateWithStackSize(void *thread_handle, tirtc_thread_routine_t routine, void *arg,
                                              int stack_size, const char *name)
{
    if (name && strcmp(name, "rtc_thread") == 0 && stack_size < CONFIG_TIRTC_RTC_THREAD_MIN_STACK_SIZE) {
        ESP_LOGD("tirtc", "rtc_thread stack %d -> %d", stack_size, CONFIG_TIRTC_RTC_THREAD_MIN_STACK_SIZE);
        stack_size = CONFIG_TIRTC_RTC_THREAD_MIN_STACK_SIZE;
    }
    return __real_freertos_ThreadCreateWithStackSize(thread_handle, routine, arg, stack_size, name);
}
