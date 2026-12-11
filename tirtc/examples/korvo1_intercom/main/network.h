#pragma once
#include "esp_err.h"

/* Connects to the configured Wi-Fi network and blocks until the device has an
 * address; reconnects by itself afterwards. */
esp_err_t network_wifi_connect(const char *ssid, const char *password);

/* Blocks until the clock is set from NTP. The SDK expects a valid system time
 * (and a default route and DNS) before TiRtcStart(). */
void network_sync_time(void);
