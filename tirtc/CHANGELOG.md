# Changelog

The component's version follows the TiRTC SDK it carries. A change to the
component alone, with the same SDK, adds a revision: `2.6.3~1`, `2.6.3~2`.

## 2.6.3 (unreleased)

- First version: TiRTC 2.6.3 for ESP32-S3, ESP32-P4, ESP32-C6 and ESP32-C3 on
  ESP-IDF 6.1, 6.0 and 5.5, and for ESP32-S31 on ESP-IDF 6.1. ESP32-P4 v1.x
  gets its own library, picked by `CONFIG_ESP32P4_SELECTS_REV_LESS_V3`.
- The library is picked by chip and ESP-IDF line and checked against its
  contract (hashes, toolchain, C library, PSRAM, FreeRTOS types, crypto, HTTP).
- Example `command_echo`: goes online on every supported chip and sends
  command messages back, as the TiRTC CLI's simulated device does; the
  settings each library needs are in the example.
- Example `korvo1_intercom`: two-way intercom on the ESP32-S31-Korvo-1.
