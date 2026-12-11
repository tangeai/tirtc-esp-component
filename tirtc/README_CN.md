# TiRTC ESP-IDF 组件

[English](README.md)

TiRTC 是设备与设备、设备与 App 之间的实时音视频和消息 SDK。这个组件把官方预编译的 TiRTC 库包装成标准 ESP-IDF 组件：在工程的 `idf_component.yml` 里加一行依赖，就能在 ESP32-S31、ESP32-S3、ESP32-P4、ESP32-C6、ESP32-C3 上发起和接听通话。

## 三步上手

**1. 加依赖**

```bash
idf.py add-dependency "tangeai/tirtc^2.6.3"
```

或者在 `main/idf_component.yml` 里写：

```yaml
dependencies:
  tangeai/tirtc: "^2.6.3"
```

新工程第一次构建会停下，打印几行配置（比如 `CONFIG_FREERTOS_HZ=1000`、PSRAM、C 库）。把它们抄进工程的 `sdkconfig.defaults`，删掉 `sdkconfig` 再构建即可。各芯片要哪几行见[工程要满足的配置](#工程要满足的配置)。

**2. 填设备凭证**

每台设备有一个设备号（Device ID）和一个设备密钥（Secret Key），由 TiRTC 平台签发。也可以让设备自己拿：用小钛组件（`tangeai/xiaotai`，在本仓库的 `xiaotai/` 目录），用户在小钛小程序里填 6 位验证码，设备就收到自己的设备号和密钥。要给自己的设备开通，见 TiRTC 文档的[申请开通](https://docs.tange.ai/products/tirtc/get-started/apply-for-access.html)。

```c
#include "tirtc/tiRTC.h"

static const TIRTCCALLBACKS callbacks = {
    .on_event = on_event,                 // TIRTC_EVENT_SYS_STARTED：上线了
    .on_conn_accepted = on_conn_accepted, // 有人呼入
    .on_conn_error = on_conn_error,       // 连接断了，随后调用 TiRtcDisconnect()
    .on_audio = on_audio,                 // 收到对端音频
};

TiRtcInit();
TiRtcSetOption(TIRTC_OPT_DEVICE_SECRET_KEY, secret, strlen(secret) + 1);
TiRtcSetOption(TIRTC_OPT_CLIENT_ID, client_id, strlen(client_id) + 1); // 板子自己的稳定标识，比如 MAC
TiRtcStart(device_id, &callbacks);        // 先等网络拿到地址、系统时间校准
```

**3. 跑示例**

示例 [`command_echo`](examples/command_echo) 在上面每颗芯片上都能跑：设备上线，客户端发来的命令消息原样发回去。库要求的配置已经写在示例里：

```bash
idf.py create-project-from-example "tangeai/tirtc^2.6.3:command_echo"
cd command_echo
idf.py set-target esp32s3        # 换成你的芯片
idf.py menuconfig        # TiRTC command echo example：Wi-Fi、设备号、密钥
idf.py build flash monitor
```

日志出现 `online as <设备号>` 就是上线了。客户端怎么连它，见[示例说明](examples/command_echo/README_CN.md)。

示例 [`korvo1_intercom`](examples/korvo1_intercom) 是 ESP32-S31-Korvo-1 上的双向对讲：

```bash
idf.py create-project-from-example "tangeai/tirtc^2.6.3:korvo1_intercom"
cd korvo1_intercom
idf.py --preview set-target esp32s31
idf.py menuconfig        # TiRTC intercom example：Wi-Fi、设备号、密钥
idf.py build flash monitor
```

日志出现 `online as <设备号>` 和 `waiting for a call` 就是上线了。用另一台设备呼叫它（同一示例填上“Device to call”），两边就能说话。详见[示例说明](examples/korvo1_intercom/README_CN.md)。

## 支持的芯片和 ESP-IDF 版本

组件按当前芯片和 ESP-IDF 版本线（主版本.次版本）自动选库：

| ESP-IDF | ESP32-S31 | ESP32-S3 | ESP32-P4 | ESP32-C6 | ESP32-C3 |
| --- | --- | --- | --- | --- | --- |
| 6.1 | ✓ | ✓ | ✓ | ✓ | ✓（见下） |
| 6.0 | — | ✓ | ✓ | ✓ | ✓（见下） |
| 5.5 | — | ✓ | ✓ | ✓ | ✓（见下） |

- ESP32-S31 只有 ESP-IDF 6.1 及以后的版本支持，在 6.1 里是预览芯片，`set-target` 要加 `--preview`。
- ESP32-P4 分两种芯片版本：v3.1 及以上（ESP-IDF 默认）和 v1.x，两者的库不能混用。v1.x 的板子在 `sdkconfig.defaults` 里写 `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y`，组件会自动换用 v1.x 的库，构建日志里显示 `esp32p4_rev1`。
- ESP32-C6 和 ESP32-C3 没有 PSRAM，TiRTC 和应用都挤在芯片内部的内存里（C6 512 KB，C3 400 KB）。C6 能通话，但要省着用内存。C3 能编译、能上线，可 TiRTC 2.6.3 建立连接时要约 80 KB 堆，C3 上一般建不起连接，要等后续省内存的 SDK 版本。
- 同一版本线里，库是用“检查过的版本”编的（6.1.0；6.0.3、6.0.2；5.5.5）。别的补丁版本也能编，构建会给一条提示。

库的来源：所有库都随组件一起发（`lib/<版本线>/<芯片>/libTiRTC.a`），编译时不用下载。配置工程时，每个库都会按它的契约（`contracts/`）核对一遍。

## 工程要满足的配置

库是按一套固定配置编出来的。配置对不上时构建会停下，并列出该写进 `sdkconfig.defaults` 的那几行，照抄即可。各芯片、各版本线要的是：

| 芯片 | ESP-IDF 6.1 | ESP-IDF 6.0 | ESP-IDF 5.5 |
| --- | --- | --- | --- |
| ESP32-S31 | picolibc，PSRAM | — | — |
| ESP32-S3 | picolibc，PSRAM | picolibc，PSRAM | newlib，PSRAM，Mbed TLS |
| ESP32-P4 v3.1 及以上 | newlib，PSRAM | newlib，PSRAM | newlib，PSRAM，Mbed TLS |
| ESP32-P4 v1.x | newlib，PSRAM | newlib，PSRAM | newlib，Mbed TLS |
| ESP32-C6 | newlib | newlib | newlib |
| ESP32-C3 | picolibc | newlib | newlib，Mbed TLS |

- picolibc 写 `CONFIG_LIBC_PICOLIBC=y`，newlib 写 `CONFIG_LIBC_NEWLIB=y`；PSRAM 写 `CONFIG_SPIRAM=y`。ESP32-S3 用 picolibc 时还要 `CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND=y`。
- “Mbed TLS”指库要用 ESP-IDF 自带 Mbed TLS 的 DES 和硬件 SHA：`CONFIG_MBEDTLS_DES_C=y`、`CONFIG_MBEDTLS_HARDWARE_SHA=y`。其余的库自带加密算法，不依赖工程的 Mbed TLS 配置。
- 所有库都要 `CONFIG_FREERTOS_HZ=1000`，并关掉 FreeRTOS 的 trace 和运行统计。

## 构建时核对什么

每个库都有一份契约（[`contracts/`](contracts)），构建时逐项核对，对不上就停：

- 库和头文件是不是契约记下的那一份（SHA-256）；
- 编译器版本和工具链发布号；
- C 库、PSRAM、FreeRTOS 节拍和 trace 设置；
- `StaticSemaphore_t`、`StaticTask_t`、`TickType_t`、`time_t` 的大小和对齐（编译期断言）；
- 自带加密的库不调用工程的 Mbed TLS，要用的库所需的 Mbed TLS 配置已打开；ESP32-S3 库里原子指令的条数；
- 库的 HTTP 客户端是否带 TLS。当前各包都只支持 `http://` 服务地址，组件给出 `TIRTC_SDK_SSL_SUPPORT=0`。

## 库从哪来

组件按下面的顺序找库，找到第一个就用，用之前都按契约核对 SHA-256：

1. 组件自带：`lib/<版本线>/<芯片>/libTiRTC.a`；
2. 本地目录：环境变量或 CMake 变量 `TIRTC_SDK_PACKAGE_DIR` 指向的目录，里面放官方包解压后的目录或 `.tgz`；
3. 缓存：`TIRTC_SDK_CACHE_DIR`（默认在构建目录下）；
4. 下载：只对已在发布站上的包；设了 `TIRTC_SDK_OFFLINE` 就不下载。

下载不下来时，构建会打印包的地址和 SHA-256，手动下载后用 `TIRTC_SDK_PACKAGE_DIR` 指过去即可。

## 组件选项

`idf.py menuconfig` → TiRTC：

| 选项 | 默认 | 作用 |
| --- | --- | --- |
| `TIRTC_RTC_THREAD_MIN_STACK_SIZE` | ESP32-S3 带 PSRAM 时 24576，其余 0 | SDK 连接线程的最小栈。S3 上设备对设备通话需要比 SDK 默认更大的栈；0 表示用 SDK 自己的大小 |

## 使用要点

- 调用 `TiRtcStart()` 前先等网络拿到地址、系统时间校准好（示例用 SNTP）。`TiRtcStart()` 会在调用它的任务上访问服务，这个任务的栈给到 24 KB。
- 回调在 SDK 线程上执行，不要阻塞，把事情交给自己的任务去做。
- 连接出错（`on_conn_error`）后调用 `TiRtcDisconnect()` 释放；调用之后句柄就不能再用。
- `stream_id` 取 0~15，同一连接里音频和视频不能共用；通话两端要约定好。
- 服务地址只能是 `http://`，传 `https://` 会返回 `TIRTC_E_INVALID_PARAMETER`。

完整接口说明见头文件 [`include/tirtc/tiRTC.h`](include/tirtc/tiRTC.h)。

## 更多

- [小钛（XiaoTai）](https://github.com/tangeai/xiaotai-esp32)：基于 TiRTC 的开源 ESP32 固件，有 AI 对讲、设备对讲、门禁等完整功能，可以当作产品级参考。

## 许可

组件里的 CMake 脚本和 C 源码用 Apache-2.0；示例用 Unlicense 或 CC0-1.0，可以随意拷进自己的产品。预编译库 `libTiRTC.a` 和头文件免费使用，可以不加修改地编进你的设备固件里分发；不许修改、反编译，也不许单独再分发。完整条款见 [LICENSE](LICENSE)。除 5.5 线的 S3、P4、C3 外，各库都内含 Mbed TLS 3.2.1，见 [THIRD_PARTY.md](THIRD_PARTY.md)。
