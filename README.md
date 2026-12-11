# TiRTC for ESP-IDF: component repository

[中文](README_CN.md)

This repository holds two ESP-IDF components and the tools to fill, build and pack them. [tirtc/](tirtc/) is TiRTC; [xiaotai/](xiaotai/) gives a device its identity (and so its TiRTC license) through a 6-digit code in the XiaoTai mini program. Their READMEs ([TiRTC](tirtc/README.md), [XiaoTai](xiaotai/README.md)) are for developers who use them.

| Path | Holds |
| --- | --- |
| `tirtc/` | The component: CMake, Kconfig, the official TiRTC headers, the contracts of every library, `packages.json` |
| `tirtc/examples/command_echo/` | The smallest example, for every chip: goes online and sends command messages back |
| `tirtc/examples/korvo1_intercom/` | Two-way intercom on the ESP32-S31-Korvo-1 |
| `xiaotai/` | The XiaoTai component: binding with a 6-digit code, the identity in NVS, the platform connection |
| `xiaotai/examples/bind_and_echo/` | Bind with a code, then go online in TiRTC and send command messages back |
| `tirtc/test_apps/build_check/` | Calls every TiRTC entry point once, to build the component on each chip; not packed |
| `tools/stage_libs.py` | Copies TiRTC archives into `tirtc/lib/` and checks them against their contracts |
| `tools/make_contract.py` | Writes a package's contract from the package itself (`--check` compares with the one in the tree) |
| `tools/contract_sdkconfig.py` | Prints the sdkconfig lines a package needs; `--table` for all of them |

`tirtc/lib/` is tracked: the libraries ship with the component. `tools/stage_libs.py` refills it when a library changes.

## Fill the libraries

```bash
python tools/stage_libs.py --from <folder> [--from <folder> ...] --clean --require-all
```

The folders hold the packages named in `tirtc/packages.json`, unpacked or as `.tgz`. Every archive is checked against its SHA-256 and contract; nothing is rebuilt or edited.

## Build

ESP-IDF 6.1, on a Linux file system (building on a Windows drive mounted in WSL is slow and can fail):

```bash
cd tirtc/examples/korvo1_intercom
idf.py --preview -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ci" set-target esp32s31
idf.py build
```

`sdkconfig.ci` fills in placeholder credentials so the whole example is built and linked; without credentials the example stops at start and the linker drops the rest.

`command_echo` builds the same way on every chip and ESP-IDF line (5.5, 6.0, 6.1; for P4 v1.x add a file with `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y` to `SDKCONFIG_DEFAULTS`). The P4 build downloads `esp_wifi_remote` from the registry, so it needs network access:

```bash
cd tirtc/examples/command_echo
idf.py -B build-esp32c6 -DSDKCONFIG=sdkconfig-esp32c6 -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ci" set-target esp32c6
idf.py -B build-esp32c6 -DSDKCONFIG=sdkconfig-esp32c6 build
```

Build checks, one per chip and ESP-IDF line, with the settings the package's contract asks for (here ESP32-C3 on ESP-IDF 6.0; add `--preview` for the ESP32-S31):

```bash
cd tirtc/test_apps/build_check
python ../../../tools/contract_sdkconfig.py --line 6.0 --target esp32c3 > sdkconfig.contract
idf.py -B build-esp32c3 -DSDKCONFIG=sdkconfig-esp32c3 -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.contract" set-target esp32c3
idf.py -B build-esp32c3 -DSDKCONFIG=sdkconfig-esp32c3 build
```

With `TIRTC_SDK_PACKAGE_DIR=<folder>` the library comes from a package folder instead of `tirtc/lib/`.

## Add a package

1. Add the package to `tirtc/packages.json` (path, SHA-256 of the `.tgz`, `origin`: `official` if it is on the release server, else `local-build`). When a chip has several packages on one line, give each its own key with `"target": "<chip>"` and a `"when"` of the sdkconfig values that pick it (`"y"` set, `"n"` not set), as the ESP32-P4 v1.x packages (`esp32p4_rev1`) do.
2. `python tools/make_contract.py --line <line> --target <key> --package <.tgz or folder>` writes the contract. Run it with the ESP-IDF environment active, for `nm`. When the package's manifest does not record FreeRTOS type sizes or PSRAM, the tool stops and asks for them (`--abi`, `--psram`); measure them, do not guess.
3. Add the chip to `targets` in `tirtc/idf_component.yml` and to the tables in the READMEs, and run its build check.

## Pack

```bash
cd tirtc
compote component pack --name tirtc --version 2.6.3 --dest-dir ../dist
```

This writes `dist/tirtc_2.6.3.tgz` with the libraries, the example and the licenses; `test_apps/` and build output are left out. Both components are published to the ESP Component Registry under the `tangeai` namespace (`tangeai/tirtc`, `tangeai/xiaotai`): `compote component upload --namespace tangeai --name tirtc --version <version>` from `tirtc/` (and the same for `xiaotai/`), after `compote registry login`.

## License

- `tirtc/`: the CMake scripts and C sources are Apache-2.0, the examples Unlicense OR CC0-1.0. The prebuilt TiRTC libraries and headers are free to use and to ship, unmodified, in the firmware of your devices. See [tirtc/LICENSE](tirtc/LICENSE).
- `xiaotai/`: MIT, see [xiaotai/LICENSE](xiaotai/LICENSE).
- `tools/`: Apache-2.0.
