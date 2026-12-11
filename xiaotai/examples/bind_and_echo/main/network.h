#pragma once
#include "esp_err.h"

/* Connects to the configured Wi-Fi network and blocks until the device has an
 * address; reconnects by itself afterwards. */
esp_err_t network_wifi_connect(const char *ssid, const char *password);
