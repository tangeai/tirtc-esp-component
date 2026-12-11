/*
 * The TiRTC archive is compiled against FreeRTOS and C library types of one
 * configuration. The build passes the sizes the archive was built with (from
 * its contract); a configuration that changes them fails here, at compile
 * time, instead of corrupting memory at run time.
 */
#include <stdalign.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

_Static_assert(sizeof(StaticSemaphore_t) == TIRTC_ABI_STATIC_SEMAPHORE,
               "TiRTC: StaticSemaphore_t differs from the archive; check the FreeRTOS settings");
_Static_assert(sizeof(StaticTask_t) == TIRTC_ABI_STATIC_TASK,
               "TiRTC: StaticTask_t differs from the archive; check the FreeRTOS settings");
_Static_assert(sizeof(TickType_t) == TIRTC_ABI_TICK, "TiRTC: TickType_t differs from the archive");
_Static_assert(sizeof(time_t) == TIRTC_ABI_TIME, "TiRTC: time_t differs from the archive");
_Static_assert(alignof(StaticSemaphore_t) == TIRTC_ABI_SEMAPHORE_ALIGNMENT,
               "TiRTC: StaticSemaphore_t alignment differs from the archive");
