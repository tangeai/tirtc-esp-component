# 命令回显

[English](README.md)

最小的 TiRTC 设备，组件支持的每颗芯片都能跑：连上 Wi-Fi、校时、用设备号上线，然后等客户端来连。客户端发来的每条命令消息，设备用同一个命令字、同样的内容原样发回去。这和 TiRTC CLI 模拟设备的行为一样，所以官方客户端示例可以直接连这块板子来试。

示例里没有音视频。要做对讲，见 [`korvo1_intercom`](../korvo1_intercom)。

## 要准备的

- 一块开发板，芯片是下面任意一种：

  | 芯片 | 说明 |
  | --- | --- |
  | ESP32-S3 | 要带 PSRAM。默认按四线 PSRAM 配；八线 PSRAM 的模组（型号以 R8 结尾，比如 N16R8）在 `sdkconfig.defaults` 里再加 `CONFIG_SPIRAM_MODE_OCT=y` |
  | ESP32-P4 | 芯片本身没有无线，Wi-Fi 走板上的 ESP32-C6（SDIO）。引脚默认按 ESP32-P4-Function-EV-Board 配，别的板子在 menuconfig 的 ESP-Hosted config 里改。v1.x 芯片加 `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y` |
  | ESP32-C6 | 没有 PSRAM，能上线、能被连 |
  | ESP32-C3 | 能上线；TiRTC 2.6.3 建连接要约 80 KB 堆，C3 上一般连不进来 |
  | ESP32-S31 | 只有 ESP-IDF 6.1；`set-target` 要加 `--preview` |

- ESP-IDF 5.5.5、6.0 或 6.1。
- 一个 2.4 GHz Wi-Fi。
- 设备号和设备密钥：见 TiRTC 文档的[申请开通](https://docs.tange.ai/products/tirtc/get-started/apply-for-access.html)；也可以用小钛组件（`tangeai/xiaotai`）让设备自己拿。

## 编译和烧录

```bash
idf.py create-project-from-example "tangeai/tirtc^2.6.3:command_echo"
cd command_echo
idf.py set-target esp32s3        # 换成你的芯片
idf.py menuconfig
idf.py build flash monitor
```

在 menuconfig 的 **TiRTC command echo example** 里填 Wi-Fi 名称和密码、设备号和密钥。服务地址留空就是 SDK 内置的地址。

TiRTC 库要求的配置已经写在示例里，不用自己加：

| 文件 | 内容 |
| --- | --- |
| `sdkconfig.defaults` | 所有芯片都要的：FreeRTOS 节拍 1000 Hz、关掉 trace，1.5 MB 应用分区 |
| `sdkconfig.defaults.<芯片>` | 这颗芯片要的：PSRAM、C 库，P4 的 Wi-Fi |
| `sdkconfig.defaults.idf<版本>[.<芯片>]` | 只在某个 ESP-IDF 版本上要的，由 [CMakeLists.txt](CMakeLists.txt) 按版本加载 |

密钥会写进 `sdkconfig` 和固件。不要把 `sdkconfig` 提交到仓库；做产品时把密钥放在受保护的分区里，不要编进固件。

示例带自己的分区表（一个 1.5 MB 的应用分区），并和 ESP-IDF 自带的示例一样，NVS 读不出来时会把整个 NVS 擦掉重建。板子上原来的固件在 NVS 里存过东西（配网信息、设备身份等），烧之前先备份。

## 能看到什么

```text
I (..) network: got address 192.168.1.23
I (..) network: time 2026-12-08 08:00:00 UTC
I (..) echo: TiRTC 2.6.3 ...
I (..) echo: online as <设备号>, waiting for clients
I (..) echo: client connected
I (..) echo: command 0x00010000, 5 bytes: "hello"
I (..) echo: client left: ...
```

出现 `online as` 就是上线了。

## 连上试一下

客户端连设备要一个一次性的连接令牌，由业务服务器用应用凭证（AppId、AccessKeyId、SecretKeyId）签发。联调时可以用 TiRTC CLI 签：

```bash
tirtc-devtools-cli token issue "<设备号>"
```

CLI 的安装和要设置的环境变量见[使用 CLI 进行接入联调](https://docs.tange.ai/products/tirtc/get-started/devtools-cli.html)。然后用官方客户端示例（见[运行示例项目](https://docs.tange.ai/products/tirtc/get-started/view-device-live-av.html)）连这个设备号、发命令，设备日志里会出现 `command ...`，客户端会收到同样的命令回来。

命令字由两端约定，开发者用 `0x10000` 及以上的值，更小的值留给 SDK 和官方应用。

## 怎么工作的

| 文件 | 做什么 |
| --- | --- |
| [main.c](main/main.c) | TiRTC 的全部调用：初始化、上线、接受连接、回发命令、断开。SDK 回调只往队列里投事件，由 TiRTC 任务处理 |
| [network.c](main/network.c) | 连 Wi-Fi、SNTP 校时 |

- 回调在 SDK 线程上执行，不能阻塞。`on_command` 的数据回调返回后就失效，所以先拷一份再投进队列。
- 同时最多两个客户端：断得不干净的客户端要等心跳超时才让出位置。
- 示例拒绝音视频订阅（`on_subscribe_audio`、`on_subscribe_video` 返回 -1）。
- `client_id` 用芯片名加 Wi-Fi MAC。它和设备号一起用来发现两块板子烧了同一个设备号。

## 常见问题

- **构建停下并列出几行配置**：示例没覆盖到的 ESP-IDF 版本或芯片版本，把列出的几行加进 `sdkconfig.defaults`，删掉 `sdkconfig` 再编。
- **`TiRTC did not start`**：检查设备号和密钥；服务地址只能是 `http://`。
- **一直没有 `online as`**：检查网络能否访问外网、系统时间是否已校准。
- **ESP32-S3 开机报 PSRAM 错误**：多半是八线 PSRAM 的模组，加 `CONFIG_SPIRAM_MODE_OCT=y`。
- **ESP32-P4 连不上 Wi-Fi**：检查板上 ESP32-C6 的 SDIO 引脚和复位脚，C6 里要烧 ESP-Hosted 的从机固件。
