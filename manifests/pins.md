# manifests/ - pin 与校验清单

> 汇总表；换 pin 先改这里，再改运行记录。本仓是独立 git 仓库；两个 vendor 仓库是带完整历史的 submodule；`external/` 永远不提交。

## 源码

| 组件 | 来源 | pin | 落点 | 许可 |
|---|---|---|---|---|
| Linux 无线栈（cfg80211/mac80211/rtw88/2 个 lib 源/76 个头） | Linux 主干 `v7.3-rc2` | `df2908090cda368b01ff43709f51890076c56157` | `linux-wireless/`（已提交） | GPL-2.0（rtw88 双许可） |
| upstream wpa_supplicant 2.12（host station） | upstream hostap `hostap_2_12`（`831364bf02710ad09c2f27d3efa92abeeb5634c0`）+ FreeBSD ports `security/wpa_supplicant` 2.12_2 | tarball sha256 `08e23937e16d0155e55cab2b51f51fbe10d80a1aa91c4e15442645059b737ef6`，9 个 port 提交 + lkpi 驱动注册提交；submodule gitlink | `third-party/wpa_supplicant/`（独立仓库，submodule） | BSD-3（1 个双许可 `radiotap.c` 不参与构建） |
| upstream hostapd 2.12（host AP） | upstream hostap `hostap_2_12`（`831364bf02710ad09c2f27d3efa92abeeb5634c0`）+ FreeBSD ports `net/hostapd` 2.12_3 | tarball sha256 `f43502561c28ba47ab77e18e1a973d07361c68cc8b14178e619bd5796b70eabd`，5 个 port 提交 + 2 个 lkpi 适配提交；submodule gitlink | `third-party/hostapd/`（独立仓库，submodule） | BSD-3（1 个双许可 `radiotap.c` 不参与构建） |
| rtw8822b 固件 | linux-firmware（kernel.org） | sha256 `a72da690597bfa99d8eb6fc2ab090d18d8ad92ac2befd35db1c9e3662d8d8418` | `external/firmware/rtw88/rtw8822b_fw.bin` | 厂商条款 |
| rtw8821c 固件 | linux-firmware（kernel.org） | sha256 `2ef409bc418549fcf294061dd0cae1fc22fd9da79b60524950b25de18732f3f0` | `external/firmware/rtw88/rtw8821c_fw.bin` | 厂商条款 |

无线栈代码严格跟随 Linux 主干 `v7.3-rc2`；仅允许 `clang-format` 格式化和已记录
的 host-port delta。

BSD LinuxKPI 兼容层、18 个 GPL-2.0 used-surface 头以及 GPL 无线栈/驱动均在本仓
（`linuxkpi/`、`linuxkpi-gpl/`、`linux-wireless/`；GPL 文本分别在
`linuxkpi-gpl/COPYING` 与 `linux-wireless/COPYING`）。构建读取的是仓内源码；
Linux 导入来源 pin 仅作溯源记录，不再需要 Linux 内核源码树。BSD LinuxKPI 初始导入
记录为 freewificam `57a7fb13`，只是历史来源。

## 拉取（不入库）

| 组件 | 校验 | 落点 |
|---|---|---|
| rtw8822b / rtw8821c 固件 | `tools/fetch-firmware.sh --check` | `external/firmware/rtw88/` |

## 校验（在本仓根执行）

| 项 | 命令 | 期望 |
|---|---|---|
| 固件 hash | `tools/fetch-firmware.sh --check` | 与上表一致 |
| GPL 未提交 | `git ls-files external` | 空 |
| tracked GPL 仅在 `linuxkpi-gpl/` 与 `linux-wireless/` | `tools/check-license.sh` | PASS |
| 两个 vendor 仓库位于记录的 submodule pin，完整保留 upstream 历史、port 提交与本次适配 | `tools/check-hostapd.sh`、`tools/check-wpa-supplicant.sh` | PASS |
| 配置树与两个 host defconfig 可解析、确定性生成 | `python3 tools/build/kconfig-gen.py --validate` | PASS |

## 目录说明

- `linuxkpi/`：BSD LinuxKPI 兼容层与 USB URB 引擎，仓内维护，无外部 pin。
- `linuxkpi-gpl/`：18 个 used-surface 裁剪 GPL 头、`COPYING`（GPL-2.0）与 README。
- `linux-wireless/`：`net/wireless`、`net/mac80211`、
  `drivers/net/wireless/realtek/rtw88`、`lib/math/reciprocal_div.c`、
  `lib/crypto/aes.c` 与编译所需的 76 个头闭包；编译 `manifests/linux-wireless.sources`
  + 两个芯片清单子集。
- `third-party/wpa_supplicant/`、`third-party/hostapd/`：独立 git 仓库（submodule），
  保留 `hostap_2_12` 完整 upstream 历史，其上叠加 FreeBSD port 提交与本次 lkpi 适配提交；
  只由 `host/Makefile` 链接。`.gitmodules` 指向 FreeBSD-WiFi 仓库的 SSH 远端
  （分支 `main`）：`git@github.com:FreeBSD-WiFi/wpa_supplicant.git`、
  `git@github.com:FreeBSD-WiFi/hostapd.git`；公共 CI 在初始化 submodule 前将这些
  SSH 地址改写为 HTTPS。
- `external/` 整目录 gitignored；只放按 hash 拉取的固件。
- 许可边界：`linuxkpi/` 无 GPL；tracked GPL 只允许在 `linuxkpi-gpl/` 与
  `linux-wireless/`，由 `tools/check-license.sh` 约束。
