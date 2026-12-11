/* Links the whole SDK surface an application uses, so a missing dependency of
 * the archive shows up as a link error. Not meant to run against the service. */
#include <stdio.h>
#include "tirtc/tiRTC.h"

static const TIRTCCALLBACKS s_callbacks;

static void on_connect(int error, tirtc_conn_t conn, void *user) {}

void app_main(void)
{
    printf("TiRTC %s\n%s\n", TiRtcGetVersion(), TiRtcGetBuildInfo());
    printf("https service addresses: %s\n", TIRTC_SDK_SSL_SUPPORT ? "yes" : "no");
    if (TiRtcInit() != 0) return;
    TiRtcSetOption(TIRTC_OPT_SERVICE_ENDPOINT, "http://127.0.0.1", sizeof("http://127.0.0.1"));
    if (TiRtcStart(NULL, &s_callbacks) == 0) {
        TiRtcConnect("build-check", NULL, on_connect, NULL);
        TiRtcStop();
    }
    TiRtcUninit();
}
