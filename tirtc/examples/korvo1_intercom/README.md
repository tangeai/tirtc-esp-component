# Korvo-1 intercom

[中文](README_CN.md)

A two-way voice intercom with TiRTC on the Espressif ESP32-S31-Korvo-1: the device goes online and waits for a call; once connected, both sides talk. It can also call another device itself.

## You need

- An ESP32-S31-Korvo-1 (ES8389 codec, two microphones, two amplifiers). The example uses the left microphone and the speakers, not the display.
- ESP-IDF 6.1 or later.
- A 2.4 GHz Wi-Fi network.
- A device ID and secret key: see [Apply for Access](https://docs.tange.ai/products/tirtc/en/get-started/apply-for-access.html) in the TiRTC docs.
- To try a call, a second end: another board running this example with "Device to call" set, or an app built with TiRTC.

## Build and flash

```bash
idf.py --preview set-target esp32s31
idf.py menuconfig
idf.py build flash monitor
```

In menuconfig, **TiRTC intercom example**:

| Option | Value |
| --- | --- |
| Wi-Fi network / password | your Wi-Fi |
| Device ID / Device secret key | this device's credentials |
| Device to call | empty: wait for calls. A device ID: call it at start, and again 5 s after each call ends |
| Connection token for the call | the one-time token for that call, issued by your server |

The other options (audio stream, volume, microphone gain, TiRTC log level) work with their defaults.

The secret key ends up in `sdkconfig` and in the firmware. Do not commit `sdkconfig`; in a product, keep the key in a protected partition, not in the build.

## What you see

```text
I (..) korvo1_audio: ES8389 ready: 16000 Hz, speaker -10 dB, mic +24 dB
I (..) network: got address 192.168.1.23
I (..) network: time 2026-12-08 08:00:00 UTC
I (..) intercom: TiRTC 2.6.3 ...
I (..) intercom: online as <device ID>
I (..) intercom: waiting for a call
I (..) intercom: call started
I (..) voice: call: sent=500 send_err=0 recv_bytes=80000 dropped=0 underruns=0
I (..) intercom: call ended: ...
```

During a call one line every 10 s: `sent` counts 20 ms frames sent, `recv_bytes` A-law bytes received (8000 a second), `underruns` playback gaps.

## How it works

| File | Does |
| --- | --- |
| [main.c](main/main.c) | Every TiRTC call: init, going online, answering or calling, hanging up. SDK callbacks only post events to a queue; the call task acts on them |
| [voice.c](main/voice.c) | Capture: 16 kHz microphone down to 8 kHz, G.711 A-law, one frame every 20 ms. Playback: received A-law into a ring buffer, decoded, up to 16 kHz, to the speakers |
| [korvo1_audio.c](main/korvo1_audio.c) | Board audio: I2C, I2S, ES8389, amplifiers |
| [network.c](main/network.c) | Wi-Fi and SNTP |

Both ends agree on G.711 A-law, 8 kHz mono, on stream 10 (`EXAMPLE_AUDIO_STREAM_ID`). The other end must send and receive the same to talk to this one.

Pins:

| Use | Pins |
| --- | --- |
| I2C (ES8389 at 0x10) | SDA GPIO0, SCL GPIO1 |
| I2S | MCLK GPIO2, BCLK GPIO3, WS GPIO4, DOUT GPIO5, DIN GPIO6 |
| Amplifier enable (active high) | GPIO7 |

The ES8389 loops the speaker signal back into capture, so capture is TDM with four slots: left microphone, loopback, right microphone, unused. Playback is standard stereo I2S on the same port with 32-bit slots, so both directions share one bit clock.

## Echo

Speaker and microphones are on the same board, so the peer hears its own voice back. The example uses the loopback channel for a simple measure: while the speakers play, the microphone is lowered by 18 dB (`EXAMPLE_ECHO_DUCKING`), which behaves much like half duplex. A product would run a real echo canceller instead, for example esp-sr's AFE, fed with the microphone and loopback channels.

## Troubleshooting

- **The build stops and lists settings**: the project's configuration does not match the TiRTC library. Add the listed lines to `sdkconfig.defaults`, delete `sdkconfig` and build again.
- **`TiRTC did not start`**: check the device ID and key; the service address must be `http://`.
- **No `online as`**: check that the network reaches the internet and that the clock was set.
- **`the connection token is used up`**: a token works once; when the cached connection parameters expire, a new token is needed.
