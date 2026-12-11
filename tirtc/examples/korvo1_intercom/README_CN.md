# Korvo-1 双向对讲

[English](README.md)

在乐鑫 ESP32-S31-Korvo-1 上用 TiRTC 做双向语音对讲：设备上线后等别人呼叫，接通后两边说话；也可以让它主动呼叫另一台设备。

## 要准备的

- ESP32-S31-Korvo-1 开发板（板载 ES8389 编解码芯片、两个麦克风、两路功放）。示例只用左麦和扬声器，不用屏幕。
- ESP-IDF 6.1 及以后。
- 一个 2.4 GHz Wi-Fi。
- 设备号和设备密钥：见 TiRTC 文档的[申请开通](https://docs.tange.ai/products/tirtc/get-started/apply-for-access.html)。
- 想自己测通话，就再准备一台设备当另一端：另一块板子跑同一个示例并设置“Device to call”，或者用接入了 TiRTC 的 App。

## 编译和烧录

```bash
idf.py --preview set-target esp32s31
idf.py menuconfig
idf.py build flash monitor
```

在 menuconfig 的 **TiRTC intercom example** 里填：

| 选项 | 填什么 |
| --- | --- |
| Wi-Fi network / password | Wi-Fi 名称和密码 |
| Device ID / Device secret key | 这台设备的设备号和密钥 |
| Device to call | 留空：等别人呼叫。填对方设备号：开机就呼叫它，挂断 5 秒后再呼叫 |
| Connection token for the call | 呼叫时用的一次性连接令牌，由你的服务器签发 |

其余选项（音频流号、音量、麦克风增益、TiRTC 日志级别）用默认值就行。

密钥会写进 `sdkconfig` 和固件。不要把 `sdkconfig` 提交到仓库；做产品时把密钥放在受保护的分区里，不要编进固件。

## 能看到什么

```text
I (..) korvo1_audio: ES8389 ready: 16000 Hz, speaker -10 dB, mic +24 dB
I (..) network: got address 192.168.1.23
I (..) network: time 2026-12-08 08:00:00 UTC
I (..) intercom: TiRTC 2.6.3 ...
I (..) intercom: online as <设备号>
I (..) intercom: waiting for a call
I (..) intercom: call started
I (..) voice: call: sent=500 send_err=0 recv_bytes=80000 dropped=0 underruns=0
I (..) intercom: call ended: ...
```

通话中每 10 秒打印一行收发统计：`sent` 是发出的 20 ms 音频帧数，`recv_bytes` 是收到的 A-law 字节数（8000 字节合 1 秒），`underruns` 是播放断流次数。

## 怎么工作的

| 文件 | 做什么 |
| --- | --- |
| [main.c](main/main.c) | TiRTC 的全部调用：初始化、上线、接听或呼叫、挂断。SDK 回调只往队列里投事件，由通话任务处理 |
| [voice.c](main/voice.c) | 采集：16 kHz 麦克风降到 8 kHz，编成 G.711 A-law，每 20 ms 一帧发出。播放：收到的 A-law 进环形缓冲，解码、升到 16 kHz 后送扬声器 |
| [korvo1_audio.c](main/korvo1_audio.c) | 板子音频：I2C、I2S、ES8389、功放 |
| [network.c](main/network.c) | 连 Wi-Fi、SNTP 校时 |

两端约定：音频用 G.711 A-law、8 kHz 单声道，在 10 号流上收发（`EXAMPLE_AUDIO_STREAM_ID`）。另一端要按同样的格式和流号收发才能互通。

板子引脚：

| 用途 | 引脚 |
| --- | --- |
| I2C（ES8389 在 0x10） | SDA GPIO0，SCL GPIO1 |
| I2S | MCLK GPIO2，BCLK GPIO3，WS GPIO4，DOUT GPIO5，DIN GPIO6 |
| 功放使能（高有效） | GPIO7 |

ES8389 把扬声器信号回采进录音通道，所以录音是 TDM 四槽：左麦、回采、右麦、空。播放用同一个 I2S 口的标准立体声，槽宽放到 32 位，两个方向共用一个位时钟。

## 回声

扬声器和麦克风在同一块板子上，对方会听到自己的回声。示例用回采通道做了一个简单处理：扬声器在响时把麦克风压低 18 dB（`EXAMPLE_ECHO_DUCKING`），效果接近半双工。做产品时换成真正的回声消除，例如 esp-sr 的 AFE，输入用这里的麦克风和回采两路。

## 常见问题

- **构建停下并列出几行配置**：组件发现工程配置和 TiRTC 库不匹配，把列出的几行加进 `sdkconfig.defaults`，删掉 `sdkconfig` 再编。
- **`TiRTC did not start`**：检查设备号和密钥；服务地址只能是 `http://`。
- **一直没有 `online as`**：检查网络能否访问外网、系统时间是否已校准。
- **`the connection token is used up`**：令牌只能用一次，连接参数缓存过期后要换新令牌。
