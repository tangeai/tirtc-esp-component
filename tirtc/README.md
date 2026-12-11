# TiRTC ESP-IDF component

[中文](README_CN.md)

TiRTC is an SDK for real-time audio, video and messages between devices and apps. This component wraps the official prebuilt TiRTC library as a standard ESP-IDF component: add one dependency to your project's `idf_component.yml` and make and answer calls on ESP32-S31, ESP32-S3, ESP32-P4, ESP32-C6 and ESP32-C3.

## Three steps

**1. Add the dependency**

```bash
idf.py add-dependency "tangeai/tirtc^2.6.3"
```

or in `main/idf_component.yml`:

```yaml
dependencies:
  tangeai/tirtc: "^2.6.3"
```

The first build of a new project stops and prints a few lines (for example `CONFIG_FREERTOS_HZ=1000`, PSRAM, the C library). Copy them into the project's `sdkconfig.defaults`, delete `sdkconfig` and build again. The lines for each chip are in [Project settings](#project-settings).

**2. Fill in the device credentials**

Each device has a device ID and a secret key, issued by the TiRTC platform. A device can also get them by itself: with the XiaoTai component (`tangeai/xiaotai`, in this repository's `xiaotai/`), the user enters a 6-digit code in the XiaoTai mini program and the device receives its ID and key. To have them issued for your own devices, see [Apply for Access](https://docs.tange.ai/products/tirtc/en/get-started/apply-for-access.html) in the TiRTC docs.

```c
#include "tirtc/tiRTC.h"

static const TIRTCCALLBACKS callbacks = {
    .on_event = on_event,                 // TIRTC_EVENT_SYS_STARTED: online
    .on_conn_accepted = on_conn_accepted, // an incoming call
    .on_conn_error = on_conn_error,       // the connection ended; call TiRtcDisconnect()
    .on_audio = on_audio,                 // audio from the peer
};

TiRtcInit();
TiRtcSetOption(TIRTC_OPT_DEVICE_SECRET_KEY, secret, strlen(secret) + 1);
TiRtcSetOption(TIRTC_OPT_CLIENT_ID, client_id, strlen(client_id) + 1); // a stable ID of the board, e.g. its MAC
TiRtcStart(device_id, &callbacks);        // after the network is up and the clock is set
```

**3. Run an example**

[`command_echo`](examples/command_echo) runs on every chip above. The device goes online and sends every command message a client sends back to it; the settings the library needs are already in the example:

```bash
idf.py create-project-from-example "tangeai/tirtc^2.6.3:command_echo"
cd command_echo
idf.py set-target esp32s3        # your chip
idf.py menuconfig        # TiRTC command echo example: Wi-Fi, device ID, secret key
idf.py build flash monitor
```

`online as <device ID>` in the log means the device is online. How to connect a client to it: the [example's README](examples/command_echo/README.md).

[`korvo1_intercom`](examples/korvo1_intercom) is a two-way intercom on the ESP32-S31-Korvo-1:

```bash
idf.py create-project-from-example "tangeai/tirtc^2.6.3:korvo1_intercom"
cd korvo1_intercom
idf.py --preview set-target esp32s31
idf.py menuconfig        # TiRTC intercom example: Wi-Fi, device ID, secret key
idf.py build flash monitor
```

`online as <device ID>` and `waiting for a call` in the log mean the device is online. Call it from another device (the same example with "Device to call" set) and both sides can talk. See the [example's README](examples/korvo1_intercom/README.md).

## Chips and ESP-IDF versions

The component picks the library for the active chip and ESP-IDF line (major.minor):

| ESP-IDF | ESP32-S31 | ESP32-S3 | ESP32-P4 | ESP32-C6 | ESP32-C3 |
| --- | --- | --- | --- | --- | --- |
| 6.1 | ✓ | ✓ | ✓ | ✓ | ✓ (see below) |
| 6.0 | — | ✓ | ✓ | ✓ | ✓ (see below) |
| 5.5 | — | ✓ | ✓ | ✓ | ✓ (see below) |

- ESP32-S31 needs ESP-IDF 6.1 or later, where it is a preview target: `set-target` needs `--preview`.
- ESP32-P4 comes in two chip revisions with libraries that must not be mixed: v3.1 and later (the ESP-IDF default) and v1.x. For a v1.x board put `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y` in `sdkconfig.defaults`; the component then takes the v1.x library and the build log shows `esp32p4_rev1`.
- ESP32-C6 and ESP32-C3 have no PSRAM; TiRTC and the application share the internal RAM (512 KB on the C6, 400 KB on the C3). Calls work on the C6 with care for memory. The C3 builds and goes online, but setting up a connection with TiRTC 2.6.3 takes about 80 KB of heap, which a C3 usually does not have; that waits for a leaner SDK release.
- Within a line the libraries were checked on 6.1.0; 6.0.3 and 6.0.2; 5.5.5. Other patch releases build, with a warning.

Where the libraries are: all of them ship in the component (`lib/<line>/<chip>/libTiRTC.a`); building needs no download. Each library is checked against its contract (`contracts/`) when the project is configured.

## Project settings

Each library is built for one configuration. When the project differs, the build stops and lists the lines to put in `sdkconfig.defaults`. Per chip and line:

| Chip | ESP-IDF 6.1 | ESP-IDF 6.0 | ESP-IDF 5.5 |
| --- | --- | --- | --- |
| ESP32-S31 | picolibc, PSRAM | — | — |
| ESP32-S3 | picolibc, PSRAM | picolibc, PSRAM | newlib, PSRAM, Mbed TLS |
| ESP32-P4 v3.1 and later | newlib, PSRAM | newlib, PSRAM | newlib, PSRAM, Mbed TLS |
| ESP32-P4 v1.x | newlib, PSRAM | newlib, PSRAM | newlib, Mbed TLS |
| ESP32-C6 | newlib | newlib | newlib |
| ESP32-C3 | picolibc | newlib | newlib, Mbed TLS |

- picolibc is `CONFIG_LIBC_PICOLIBC=y`, newlib `CONFIG_LIBC_NEWLIB=y`, PSRAM `CONFIG_SPIRAM=y`. ESP32-S3 with picolibc also needs `CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND=y`.
- "Mbed TLS": the library uses DES and hardware SHA from ESP-IDF's Mbed TLS (`CONFIG_MBEDTLS_DES_C=y`, `CONFIG_MBEDTLS_HARDWARE_SHA=y`). The other libraries carry their own crypto and do not depend on the project's Mbed TLS settings.
- Every library needs `CONFIG_FREERTOS_HZ=1000`, with FreeRTOS trace and run-time stats off.

## What the build checks

Every library has a contract ([`contracts/`](contracts)), checked at build time; any mismatch stops the build:

- the library and headers are the ones the contract records (SHA-256);
- compiler version and toolchain release;
- C library, PSRAM, FreeRTOS tick rate and trace settings;
- size and alignment of `StaticSemaphore_t`, `StaticTask_t`, `TickType_t`, `time_t` (compile-time assertions);
- libraries with their own crypto do not call the project's Mbed TLS, and the others find the Mbed TLS settings they need; the number of hardware atomics in ESP32-S3 libraries;
- whether the library's HTTP client has TLS. All current packages take `http://` service addresses only; the component defines `TIRTC_SDK_SSL_SUPPORT=0`.

## Where the library comes from

The component takes the first of these that has the library, and checks its SHA-256 against the contract:

1. shipped: `lib/<line>/<chip>/libTiRTC.a`;
2. local: the folder in `TIRTC_SDK_PACKAGE_DIR` (environment or CMake variable), holding official packages unpacked or as `.tgz`;
3. cache: `TIRTC_SDK_CACHE_DIR` (default: inside the build directory);
4. download: only for packages on the release server, and not when `TIRTC_SDK_OFFLINE` is set.

When a download fails the build prints the package's URL and SHA-256; download it yourself and point `TIRTC_SDK_PACKAGE_DIR` at it.

## Component options

`idf.py menuconfig` → TiRTC:

| Option | Default | Effect |
| --- | --- | --- |
| `TIRTC_RTC_THREAD_MIN_STACK_SIZE` | 24576 on ESP32-S3 with PSRAM, otherwise 0 | Minimum stack of the SDK's connection worker. Device-to-device calls on S3 need more than the SDK's default; 0 keeps the SDK's size |

## Things to know

- Start the SDK after the network has an address and the clock is set (the example uses SNTP). `TiRtcStart()` talks to the service on the calling task: give that task 24 KB of stack.
- Callbacks run on SDK threads. Do not block in them; hand the work to your own task.
- After `on_conn_error`, call `TiRtcDisconnect()`; the handle is invalid once it returns.
- `stream_id` is 0-15, unique per connection across audio and video; both ends of a call agree on it.
- Service addresses must be `http://`; `https://` returns `TIRTC_E_INVALID_PARAMETER`.

The full API is documented in [`include/tirtc/tiRTC.h`](include/tirtc/tiRTC.h) (in Chinese).

## More

- [XiaoTai](https://github.com/tangeai/xiaotai-esp32): open-source ESP32 firmware built on TiRTC, with AI talk, device intercom and door entry; a product-grade reference.

## License

The CMake scripts and C sources are Apache-2.0; the examples are Unlicense OR CC0-1.0, copy them freely. The prebuilt `libTiRTC.a` and its headers are free to use and to ship, unmodified, in the firmware of your devices; they may not be modified, reverse engineered or distributed on their own. The full terms are in [LICENSE](LICENSE). All libraries except the 5.5 ones for S3, P4 and C3 contain Mbed TLS 3.2.1: see [THIRD_PARTY.md](THIRD_PARTY.md).
