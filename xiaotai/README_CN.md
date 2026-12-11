# 小钛 ESP-IDF 组件

[English](README.md)

让 ESP32 设备从小钛开放平台拿到自己的身份，并保持在线。设备第一次开机时会给出一个 6 位验证码，用户在小钛小程序里填上后，设备就收到自己的设备号和密钥，并存进 NVS。以后每次开机，设备直接登录上线。

这套身份也是设备的 TiRTC 凭证，直接交给 `TiRtcStart()` 就行，不用再去找人要设备号和密钥。

## 流程

```
设备                              小钛平台                      小钛小程序
 |-- 上报 MAC ----------------------->|
 |<------------------- 6 位验证码 ----|
 |   显示或播报验证码                                             用户填码
 |                                    |<------------------------- 确认 --|
 |<------------------ 设备号 + 密钥 --|
 |-- 存进 NVS，再回确认 -------------->|
 |-- 登录，保持连接（以后每次开机从这一步开始）
 |-- TiRtcStart(设备号) -------------> TiRTC
```

## 三步上手

**1. 加依赖**

```yaml
# main/idf_component.yml
dependencies:
  tangeai/xiaotai: "^0.1.0"
```

ESP-IDF 6.0 起，MQTT 和 cJSON 不在 ESP-IDF 里了，组件会自动从组件库带上 `espressif/mqtt` 和 `espressif/cjson`。

**2. 联网后启动**

```c
#include "xiaotai.h"

static void on_xiaotai(const xiaotai_event_t *event, void *ctx)
{
    switch (event->id) {
    case XIAOTAI_EVENT_CODE:  // 把 event->code 显示在屏幕上，或念出来
        break;
    case XIAOTAI_EVENT_READY: // 身份有了：通知自己的任务去启动 TiRTC
        break;
    default:
        break;
    }
}

nvs_flash_init();
/* ……连上 Wi-Fi…… */
const xiaotai_config_t config = {.on_event = on_xiaotai};
xiaotai_start(&config);
```

**3. 用这套身份启动 TiRTC**

在自己的任务里做，不要在事件回调里做（`TiRtcStart()` 要和服务端通信，会卡住回调）：

```c
xiaotai_identity_t id;
xiaotai_get_identity(&id);
TiRtcInit();
if (id.tirtc_endpoint[0])
    TiRtcSetOption(TIRTC_OPT_SERVICE_ENDPOINT, id.tirtc_endpoint, strlen(id.tirtc_endpoint) + 1);
TiRtcSetOption(TIRTC_OPT_DEVICE_SECRET_KEY, id.device_secret, strlen(id.device_secret) + 1);
TiRtcSetOption(TIRTC_OPT_CLIENT_ID, id.client_id, strlen(id.client_id) + 1);
TiRtcStart(id.device_id, &callbacks);
memset(&id, 0, sizeof(id)); // 密钥用完就擦掉
```

完整的例子见 [`bind_and_echo`](examples/bind_and_echo/README_CN.md)：填码绑定，然后在 TiRTC 上线、回显命令消息。

## 事件

事件都在小钛任务里回调。回调要快，平台连接会等它执行完。

| 事件 | 什么时候 | 应用做什么 |
| --- | --- | --- |
| `XIAOTAI_EVENT_CODE` | 验证码准备好了 | 显示或播报 `event->code`，它在 `event->seconds_left` 秒内有效 |
| `XIAOTAI_EVENT_CODE_EXPIRED` | 验证码过期了，没人填 | 不用做什么，新码随后就到 |
| `XIAOTAI_EVENT_BOUND` | 绑定成功，身份已存好 | 可以提示“绑定成功” |
| `XIAOTAI_EVENT_READY` | 身份有效，每次开机一次 | 调 `xiaotai_get_identity()`，启动 TiRTC |
| `XIAOTAI_EVENT_ONLINE` / `OFFLINE` | 和平台的连接通了、断了 | 断了组件会自己重连 |
| `XIAOTAI_EVENT_UNBOUND` | 用户在小程序里删了这台设备 | 新验证码随后就到；再绑回来，设备号不变 |
| `XIAOTAI_EVENT_MESSAGE` | 平台发来一条消息（JSON） | 按 `type` 处理；如果是命令，组件已经替你回了确认 |

## 设置

在 menuconfig 的 **XiaoTai** 菜单里：

| 选项 | 默认 | 说明 |
| --- | --- | --- |
| Service discovery address | `http://ep-open.tangeopen.com/services` | 测试时用预发环境：`http://ep-open.tangeopen.com/pre/services` |
| NTP server | `ntp.aliyun.com` | 只在别处没启动 SNTP 时用 |
| NVS namespace of the identity | `xiaotai` | 身份存在哪个 NVS 命名空间 |
| Largest platform message | 4096 | 更长的消息会被丢掉，日志里会记一行 |
| Stack of the XiaoTai task | 8192 | 服务地址用 `https://`，或者回调里活多，就调大 |

## 要知道的

- **网络和 NVS 由应用负责。** 先 `nvs_flash_init()`，再连网，最后 `xiaotai_start()`。组件会等设备拿到 IP 地址、系统时间校准好之后才开始。
- **平台靠 MAC 认设备。** 默认用 Wi-Fi 的 STA MAC（ESP32-P4 上是板上那颗 Wi-Fi 芯片的 MAC）；没有 Wi-Fi 的设备用芯片的基础 MAC。要用别的 MAC，填在 `config.mac` 里，而且以后换固件也要保持不变。
- **身份以明文存在 NVS 里。** 量产产品请打开 NVS 加密和 flash 加密。组件的日志里不会出现密钥和令牌。
- **擦掉 NVS 就丢了身份。** 比如 `idf.py erase-flash` 之后，设备会重新要验证码。想把设备转给另一个账号，先在小程序里删掉它。
- **组件只管身份和在线。** 对讲、AI 对话这些功能在小钛的完整固件里。

## 支持的版本

ESP-IDF 5.5、6.0、6.1。组件本身不限芯片，有网就能用。示例在 ESP32-S31、ESP32-S3、ESP32-P4、ESP32-C6、ESP32-C3 上编译通过。

## 许可

MIT，见 [LICENSE](LICENSE)。
