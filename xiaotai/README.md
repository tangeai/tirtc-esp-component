# XiaoTai ESP-IDF component

[中文](README_CN.md)

An ESP32 device gets its identity from the XiaoTai open platform and stays online. On first boot the device shows a 6-digit code. Once the user enters it in the XiaoTai mini program, the device receives its device ID and secret key and keeps them in NVS. On every later boot it logs in directly.

The identity is also the device's TiRTC license: hand it to `TiRtcStart()`, with no device ID or key to request from anyone.

## How it works

```
device                            XiaoTai platform               mini program
 |-- report MAC -------------------->|
 |<----------------- 6-digit code ---|
 |   show or speak the code                                     user enters it
 |                                    |<----------------------- confirm --|
 |<------------ device ID + key -----|
 |-- store in NVS, then acknowledge ->|
 |-- log in, stay connected (every later boot starts here)
 |-- TiRtcStart(device ID) ----------> TiRTC
```

## Three steps

**1. Add the dependency**

```yaml
# main/idf_component.yml
dependencies:
  tangeai/xiaotai: "^0.1.0"
```

From ESP-IDF 6.0 on, MQTT and cJSON are no longer part of ESP-IDF; the component brings `espressif/mqtt` and `espressif/cjson` from the registry by itself.

**2. Start it once the network is up**

```c
#include "xiaotai.h"

static void on_xiaotai(const xiaotai_event_t *event, void *ctx)
{
    switch (event->id) {
    case XIAOTAI_EVENT_CODE:  // show event->code on a screen, or speak it
        break;
    case XIAOTAI_EVENT_READY: // the identity is there: tell your task to start TiRTC
        break;
    default:
        break;
    }
}

nvs_flash_init();
/* ... join Wi-Fi ... */
const xiaotai_config_t config = {.on_event = on_xiaotai};
xiaotai_start(&config);
```

**3. Start TiRTC with the identity**

On your own task, not in the event callback (`TiRtcStart()` talks to the service and would hold the callback up):

```c
xiaotai_identity_t id;
xiaotai_get_identity(&id);
TiRtcInit();
if (id.tirtc_endpoint[0])
    TiRtcSetOption(TIRTC_OPT_SERVICE_ENDPOINT, id.tirtc_endpoint, strlen(id.tirtc_endpoint) + 1);
TiRtcSetOption(TIRTC_OPT_DEVICE_SECRET_KEY, id.device_secret, strlen(id.device_secret) + 1);
TiRtcSetOption(TIRTC_OPT_CLIENT_ID, id.client_id, strlen(id.client_id) + 1);
TiRtcStart(id.device_id, &callbacks);
memset(&id, 0, sizeof(id)); // wipe the secret key when done
```

The whole thing is in [`bind_and_echo`](examples/bind_and_echo/README.md): bind with a code, then go online in TiRTC and echo command messages.

## Events

Events are called on the XiaoTai task. Keep the callback short: the platform connection waits for it.

| Event | When | What the application does |
| --- | --- | --- |
| `XIAOTAI_EVENT_CODE` | A code is ready | Show or speak `event->code`; it is valid for `event->seconds_left` s |
| `XIAOTAI_EVENT_CODE_EXPIRED` | The code ran out unused | Nothing; a new code follows |
| `XIAOTAI_EVENT_BOUND` | Bound; the identity is stored | Say "bound", if you like |
| `XIAOTAI_EVENT_READY` | The identity is valid; once per boot | Call `xiaotai_get_identity()`, start TiRTC |
| `XIAOTAI_EVENT_ONLINE` / `OFFLINE` | The platform connection came up / dropped | The component reconnects by itself |
| `XIAOTAI_EVENT_UNBOUND` | The user removed the device in the mini program | A new code follows; binding it again keeps the device ID |
| `XIAOTAI_EVENT_MESSAGE` | A message from the platform (JSON) | Handle it by `type`; commands are already acknowledged |

## Settings

In menuconfig, menu **XiaoTai**:

| Option | Default | Notes |
| --- | --- | --- |
| Service discovery address | `http://ep-open.tangeopen.com/services` | Pre-release, for testing: `http://ep-open.tangeopen.com/pre/services` |
| NTP server | `ntp.aliyun.com` | Used only when nothing else started SNTP |
| NVS namespace of the identity | `xiaotai` | |
| Largest platform message | 4096 | Longer messages are dropped (and logged) |
| Stack of the XiaoTai task | 8192 | Raise it for `https://` service addresses or a heavy callback |

## Good to know

- **The application owns the network and NVS.** Call `nvs_flash_init()`, join the network, then `xiaotai_start()`. The component waits for an IP address and a set clock before it begins.
- **The platform knows the device by its MAC.** By default the Wi-Fi station MAC (on ESP32-P4, that of the Wi-Fi chip on the board); without Wi-Fi, the chip's base MAC. To use another, set `config.mac`, and keep it the same across firmware versions.
- **The identity is stored in plain text in NVS.** In a product, enable NVS encryption and flash encryption. The component never logs the key or a token.
- **Erasing NVS loses the identity.** After `idf.py erase-flash`, for example, the device asks for a code again. To hand a device to another account, remove it in the mini program first.
- **The component does identity and connection only.** Intercom, AI chat and the rest are in the full XiaoTai firmware.

## Supported versions

ESP-IDF 5.5, 6.0 and 6.1. The component itself works on any chip with a network. The example builds for ESP32-S31, ESP32-S3, ESP32-P4, ESP32-C6 and ESP32-C3.

## License

MIT, see [LICENSE](LICENSE).
