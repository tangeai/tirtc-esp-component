# 验证码绑定 + 命令回显

[English](README.md)

最小的小钛设备，组件支持的每颗芯片都能跑。第一次开机时，板子连上 Wi-Fi，打印一个 6 位验证码；你在小钛小程序里填上这个码，板子就拿到自己的设备号和密钥，然后在 TiRTC 上线。上线后，客户端发来的每条命令消息，板子都用同一个命令字、同样的内容原样发回去，和 TiRTC 组件的 [`command_echo`](../../../tirtc/examples/command_echo/README_CN.md) 一样。

以后再开机就不要码了，直接上线。

## 要准备的

- 一块开发板，芯片是 ESP32-S3、ESP32-P4、ESP32-C6、ESP32-C3 或 ESP32-S31，flash 至少 4 MB（示例的应用分区是 3 MB）。各芯片的注意事项和 [`command_echo`](../../../tirtc/examples/command_echo/README_CN.md#要准备的) 相同。
- ESP-IDF 5.5.5、6.0 或 6.1。
- 一个 2.4 GHz Wi-Fi。
- 手机上登录了你账号的小钛小程序。

不需要设备号和密钥，它们由绑定得来。

## 编译和烧录

```bash
idf.py create-project-from-example "tangeai/xiaotai^0.1.0:bind_and_echo"
cd bind_and_echo
idf.py set-target esp32s3        # 换成你的芯片；ESP32-S31 要加 --preview
idf.py menuconfig                # XiaoTai bind and echo example：填 Wi-Fi
idf.py build flash monitor
```

TiRTC 库要求的配置已经写在示例的 `sdkconfig.defaults*` 里，不用自己加。

## 绑定

板子连上网以后，日志里会出现验证码：

```
I (6210) xiaotai: code 123456: enter it in the XiaoTai mini program within 190 s
I (6210) example: +--------------------------------------------------+
I (6210) example: |  XiaoTai code  123456    valid for 190 s          |
```

打开小钛小程序，进“添加设备 → 验证码绑定”，填上这 6 位数。几秒后日志会依次打印：

```
I (31450) xiaotai: bound as <设备号>
I (31780) xiaotai: ready as <设备号>
I (32010) xiaotai: online
I (33120) example: TiRTC online as <设备号>, waiting for clients
```

`online` 表示设备已经连上小钛平台，`TiRTC online` 表示设备已经在 TiRTC 上线、能被连接了。

验证码大约 3 分钟有效。过期了没关系，板子会自己换一个新码。

## 试回显

客户端连上 `<设备号>` 后发命令消息，板子会原样发回来，日志里记一行 `command 0x…`。客户端怎么连，见 [`command_echo` 的说明](../../../tirtc/examples/command_echo/README_CN.md)。

## 重新绑定

- **在小程序里删掉设备：** 板子会收到通知，自己给出新验证码。再绑回来，设备号不变。
- **开发时想从头来：** 先在小程序里删掉设备，再在 menuconfig 里勾上 **Forget the stored identity at boot**，或者直接 `idf.py erase-flash`。

## 用预发环境测试

在 menuconfig 的 **XiaoTai → Service discovery address** 里填 `http://ep-open.tangeopen.com/pre/services`。
