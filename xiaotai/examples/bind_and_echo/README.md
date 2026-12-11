# Bind with a code, then echo

[中文](README_CN.md)

The smallest XiaoTai device, for every chip the components support. On first boot the board joins Wi-Fi and prints a 6-digit code. Enter the code in the XiaoTai mini program: the board receives its device ID and secret key and goes online in TiRTC. Online, it answers every command message a client sends with the same command word and payload, as [`command_echo`](../../../tirtc/examples/command_echo/README.md) in the TiRTC component does.

Later boots need no code: the board goes online directly.

## What you need

- A development board with an ESP32-S3, ESP32-P4, ESP32-C6, ESP32-C3 or ESP32-S31, and at least 4 MB of flash (the example's app partition is 3 MB). The notes per chip are those of [`command_echo`](../../../tirtc/examples/command_echo/README.md#what-you-need).
- ESP-IDF 5.5.5, 6.0 or 6.1.
- A 2.4 GHz Wi-Fi network.
- The XiaoTai mini program on a phone, signed in to your account.

No device ID or secret key: the binding gives them.

## Build and flash

```bash
idf.py create-project-from-example "tangeai/xiaotai^0.1.0:bind_and_echo"
cd bind_and_echo
idf.py set-target esp32s3        # your chip; ESP32-S31 needs --preview
idf.py menuconfig                # XiaoTai bind and echo example: Wi-Fi
idf.py build flash monitor
```

The settings the TiRTC library needs are in the example's `sdkconfig.defaults*` already.

## Bind

Once the board is on the network, the log shows the code:

```
I (6210) xiaotai: code 123456: enter it in the XiaoTai mini program within 190 s
I (6210) example: +--------------------------------------------------+
I (6210) example: |  XiaoTai code  123456    valid for 190 s          |
```

In the XiaoTai mini program, open Add device -> Bind with a code and enter the six digits. A few seconds later:

```
I (31450) xiaotai: bound as <device ID>
I (31780) xiaotai: ready as <device ID>
I (32010) xiaotai: online
I (33120) example: TiRTC online as <device ID>, waiting for clients
```

`online` means the device is connected to the XiaoTai platform; `TiRTC online` means it is online in TiRTC and can be connected to.

A code is valid for about three minutes. When it runs out, the board gets a new one by itself.

## Try the echo

A client that connects to `<device ID>` and sends command messages gets them back; the board logs a `command 0x...` line for each. How a client connects: see the [`command_echo` README](../../../tirtc/examples/command_echo/README.md).

## Bind again

- **Remove the device in the mini program:** the board hears it and shows a new code. Binding it again keeps the device ID.
- **Start over during development:** remove the device in the mini program, then tick **Forget the stored identity at boot** in menuconfig, or run `idf.py erase-flash`.

## Test against the pre-release platform

Set menuconfig **XiaoTai -> Service discovery address** to `http://ep-open.tangeopen.com/pre/services`.
