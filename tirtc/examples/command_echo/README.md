# Command echo

[中文](README_CN.md)

The smallest TiRTC device, for every chip the component supports: it joins Wi-Fi, sets its clock, goes online under its device ID and waits for clients. Every command message a client sends comes back with the same command word and payload. The simulated device of the TiRTC CLI does the same, so the official client samples can connect to this board to try it.

There is no audio or video here. For an intercom, see [`korvo1_intercom`](../korvo1_intercom).

## What you need

- A board with one of these chips:

  | Chip | Notes |
  | --- | --- |
  | ESP32-S3 | With PSRAM. Quad PSRAM is the default; modules with octal PSRAM (names ending R8, such as N16R8) also need `CONFIG_SPIRAM_MODE_OCT=y` in `sdkconfig.defaults` |
  | ESP32-P4 | The chip has no radio; Wi-Fi goes through the ESP32-C6 on the board (SDIO). The pins default to the ESP32-P4-Function-EV-Board; for other boards set them in menuconfig under ESP-Hosted config. v1.x chips add `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y` |
  | ESP32-C6 | No PSRAM; goes online and accepts clients |
  | ESP32-C3 | Goes online; TiRTC 2.6.3 needs about 80 KB of heap to set up a connection, which a C3 usually does not have |
  | ESP32-S31 | ESP-IDF 6.1 only; `set-target` needs `--preview` |

- ESP-IDF 5.5.5, 6.0 or 6.1.
- A 2.4 GHz Wi-Fi network.
- A device ID and secret key: see [Apply for Access](https://docs.tange.ai/products/tirtc/en/get-started/apply-for-access.html) in the TiRTC docs, or let the device get its own with the XiaoTai component (`tangeai/xiaotai`).

## Build and flash

```bash
idf.py create-project-from-example "tangeai/tirtc^2.6.3:command_echo"
cd command_echo
idf.py set-target esp32s3        # your chip
idf.py menuconfig
idf.py build flash monitor
```

In menuconfig, **TiRTC command echo example** takes the Wi-Fi name and password, the device ID and the secret key. Leave the service endpoint empty for the SDK's built-in one.

The settings the TiRTC library needs are already in the example:

| File | What |
| --- | --- |
| `sdkconfig.defaults` | For every chip: FreeRTOS tick 1000 Hz, trace off, a 1.5 MB app partition |
| `sdkconfig.defaults.<chip>` | For this chip: PSRAM, the C library, Wi-Fi on the P4 |
| `sdkconfig.defaults.idf<version>[.<chip>]` | Only for one ESP-IDF version; [CMakeLists.txt](CMakeLists.txt) adds the file for the version in use |

The secret key ends up in `sdkconfig` and in the firmware. Do not commit `sdkconfig`; in a product, keep the key in a protected partition, not in the build.

The example brings its own partition table (one 1.5 MB app partition) and, like ESP-IDF's own examples, erases and rebuilds the whole NVS when it cannot read it. If the board's previous firmware kept anything in NVS (Wi-Fi settings, a device identity), back it up before flashing.

## What you see

```text
I (..) network: got address 192.168.1.23
I (..) network: time 2026-12-08 08:00:00 UTC
I (..) echo: TiRTC 2.6.3 ...
I (..) echo: online as <device ID>, waiting for clients
I (..) echo: client connected
I (..) echo: command 0x00010000, 5 bytes: "hello"
I (..) echo: client left: ...
```

`online as` means the device is online.

## Try it

A client needs a one-time connection token to connect to a device, signed by your business server with the app credentials (AppId, AccessKeyId, SecretKeyId). For testing, the TiRTC CLI signs one:

```bash
tirtc-devtools-cli token issue "<device ID>"
```

How to install the CLI and which environment variables it needs: [Use DevTools CLI for Integration Testing](https://docs.tange.ai/products/tirtc/en/get-started/devtools-cli.html). Then connect an official client sample (see [Run Sample Projects](https://docs.tange.ai/products/tirtc/en/get-started/view-device-live-av.html)) to this device ID and send a command: the device logs `command ...` and the client gets the same command back.

The two sides agree on command words. Developers use `0x10000` and up; smaller values belong to the SDK and the official apps.

## How it works

| File | What it does |
| --- | --- |
| [main.c](main/main.c) | Every TiRTC call: init, going online, accepting clients, echoing commands, disconnecting. SDK callbacks only post events to a queue; the TiRTC task handles them |
| [network.c](main/network.c) | Wi-Fi and SNTP |

- Callbacks run on SDK threads and must not block. The payload passed to `on_command` is gone when the callback returns, so it is copied before it is queued.
- Two clients at most at a time: a client that drops without closing keeps its slot until the heartbeat times out.
- The example refuses audio and video subscriptions (`on_subscribe_audio` and `on_subscribe_video` return -1).
- `client_id` is the chip name and the Wi-Fi MAC. With the device ID it catches two boards flashed with the same ID.

## Troubleshooting

- **The build stops and lists settings**: an ESP-IDF version or chip revision the example does not cover. Add the listed lines to `sdkconfig.defaults`, delete `sdkconfig` and build again.
- **`TiRTC did not start`**: check the device ID and secret key; the service endpoint must be `http://`.
- **No `online as`**: check that the network reaches the internet and that the clock is set.
- **ESP32-S3 stops at boot with a PSRAM error**: most likely octal PSRAM; add `CONFIG_SPIRAM_MODE_OCT=y`.
- **ESP32-P4 does not join Wi-Fi**: check the SDIO and reset pins of the ESP32-C6 on the board; the C6 runs the ESP-Hosted slave firmware.
