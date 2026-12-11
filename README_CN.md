# TiRTC ESP-IDF 组件仓库

[English](README.md)

这个仓库放两个 ESP-IDF 组件，以及填充、编译、打包它们用的工具。[tirtc/](tirtc/) 是 TiRTC；[xiaotai/](xiaotai/) 让设备在小钛小程序里填 6 位验证码拿到自己的身份，这套身份也就是它的 TiRTC 凭证。两个组件的说明（[TiRTC](tirtc/README_CN.md)、[小钛](xiaotai/README_CN.md)）是写给使用组件的开发者的。

| 路径 | 放什么 |
| --- | --- |
| `tirtc/` | 组件：CMake、Kconfig、官方 TiRTC 头文件、每个库的契约、`packages.json` |
| `tirtc/examples/command_echo/` | 每颗芯片都能跑的最小示例：上线，命令消息原样发回 |
| `tirtc/examples/korvo1_intercom/` | ESP32-S31-Korvo-1 上的双向对讲示例 |
| `xiaotai/` | 小钛组件：6 位验证码绑定、身份存 NVS、和平台保持连接 |
| `xiaotai/examples/bind_and_echo/` | 填码绑定，然后在 TiRTC 上线、命令消息原样发回 |
| `tirtc/test_apps/build_check/` | 把 TiRTC 每个入口调用一次，用来在各芯片上编译组件；不进组件包 |
| `tools/stage_libs.py` | 把 TiRTC 库复制到 `tirtc/lib/`，并按契约逐个核对 |
| `tools/make_contract.py` | 从包本身生成它的契约（`--check` 只和仓库里的比对） |
| `tools/contract_sdkconfig.py` | 打印某个包要求的 sdkconfig 行；`--table` 列出全部 |

`tirtc/lib/` 进版本库：库随组件一起发。换库时用 `tools/stage_libs.py` 重新填。

## 填充库

```bash
python tools/stage_libs.py --from <目录> [--from <目录> ...] --clean --require-all
```

目录里放 `tirtc/packages.json` 列出的包，解开的目录或 `.tgz` 都行。每个库都核对 SHA-256 和契约，不重编、不改动。

## 编译

用 ESP-IDF 6.1，在 Linux 文件系统里编（在 WSL 挂载的 Windows 盘上编很慢，还可能失败）：

```bash
cd tirtc/examples/korvo1_intercom
idf.py --preview -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ci" set-target esp32s31
idf.py build
```

`sdkconfig.ci` 填了占位凭证，让整个示例都参与编译和链接；不填凭证时示例一启动就停，链接器会把其余代码丢掉。

`command_echo` 在每个芯片、每条版本线上都这样编（ESP-IDF 5.5、6.0、6.1 都行；P4 v1.x 在 `SDKCONFIG_DEFAULTS` 里再加一个写着 `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y` 的文件）。P4 要从组件库下载 `esp_wifi_remote`，编译时要能联网：

```bash
cd tirtc/examples/command_echo
idf.py -B build-esp32c6 -DSDKCONFIG=sdkconfig-esp32c6 -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ci" set-target esp32c6
idf.py -B build-esp32c6 -DSDKCONFIG=sdkconfig-esp32c6 build
```

编译检查按芯片和 ESP-IDF 版本线各编一次，配置取自包的契约（下面以 ESP-IDF 6.0 上的 ESP32-C3 为例；ESP32-S31 要加 `--preview`）：

```bash
cd tirtc/test_apps/build_check
python ../../../tools/contract_sdkconfig.py --line 6.0 --target esp32c3 > sdkconfig.contract
idf.py -B build-esp32c3 -DSDKCONFIG=sdkconfig-esp32c3 -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.contract" set-target esp32c3
idf.py -B build-esp32c3 -DSDKCONFIG=sdkconfig-esp32c3 build
```

设了 `TIRTC_SDK_PACKAGE_DIR=<包目录>` 时，库从包目录取，不用 `tirtc/lib/`。

## 加一个包

1. 在 `tirtc/packages.json` 里登记这个包：路径、`.tgz` 的 SHA-256、`origin`（在发布站上写 `official`，否则写 `local-build`）。同一芯片在一条版本线上有几个包时，每个包用自己的键，写上 `"target": "<芯片>"` 和选中它的 sdkconfig 条件 `"when"`（`"y"` 表示打开，`"n"` 表示没打开），参照 ESP32-P4 v1.x 的 `esp32p4_rev1`。
2. 运行 `python tools/make_contract.py --line <版本线> --target <键> --package <.tgz 或目录>` 生成契约。要先启用 ESP-IDF 环境，脚本要用 `nm`。包的清单没记录 FreeRTOS 类型大小或 PSRAM 时，脚本会停下要你给（`--abi`、`--psram`）；要实测，不要猜。
3. 把芯片加进 `tirtc/idf_component.yml` 的 `targets` 和两份 README 的表格，再跑一遍它的编译检查。

## 打包

```bash
cd tirtc
compote component pack --name tirtc --version 2.6.3 --dest-dir ../dist
```

生成的 `dist/tirtc_2.6.3.tgz` 里有库、示例和许可证，不含 `test_apps/` 和编译产物。两个组件都发到乐鑫组件库的 `tangeai` 命名空间（`tangeai/tirtc`、`tangeai/xiaotai`）：先 `compote registry login`，再在 `tirtc/` 里 `compote component upload --namespace tangeai --name tirtc --version <版本>`（`xiaotai/` 同样）。

## 许可

- `tirtc/`：CMake 脚本和 C 源码用 Apache-2.0，示例用 Unlicense 或 CC0-1.0。预编译的 TiRTC 库和头文件免费使用，可以不加修改地编进你的设备固件里分发。见 [tirtc/LICENSE](tirtc/LICENSE)。
- `xiaotai/`：MIT，见 [xiaotai/LICENSE](xiaotai/LICENSE)。
- `tools/`：Apache-2.0。
