# manifests/ — pin 与校验清单

> 汇总表；**每条 run 仍要写自己用的 pin**。换 pin 先改这里，再改 run。
> 本仓是独立 git 仓库；`external/` 永远不提交。

## 源码

| 组件 | 来源 | pin | 落点 | 许可 |
|---|---|---|---|---|
| Linux 无线栈（cfg80211/mac80211/rtw88/2 个 lib 源/76 个头） | 本机 Linux 7.3-rc2 树 `b98a1dfd` | `b98a1dfd4661670b9e16d9c74da43e0389ef7e62`（v7.3-rc2，2026-11-13；2026-12-16 导入） | `linux-wireless/`（已提交） | GPL-2.0（rtw88 双许可） |
| libusb 后端行为参考 | `../../../project_openipc_wcam/userspace-wifi-hal` | `282837bff1dd` | 只读参考，不构建 | BSD-3 |
| rtw8822b 固件 | linux-firmware（kernel.org） | sha256 `a72da690597bfa99d8eb6fc2ab090d18d8ad92ac2befd35db1c9e3662d8d8418` | `external/firmware/rtw88/rtw8822b_fw.bin` | 厂商条款 |
| rtw8821c 固件 | linux-firmware（kernel.org） | sha256 `2ef409bc418549fcf294061dd0cae1fc22fd9da79b60524950b25de18732f3f0`，139472 B | `external/firmware/rtw88/rtw8821c_fw.bin` | 厂商条款 |

BSD LinuxKPI 兼容层、18 个 GPL-2.0 used-surface 头以及 GPL 无线栈/驱动均已在
本仓（`linuxkpi/`、`linuxkpi-gpl/`、`linux-wireless/`；GPL 文本分别在
`linuxkpi-gpl/COPYING` 与 `linux-wireless/COPYING`）。构建不再读取 Linux 内核
源码树；Linux 导入来源 pin 仅作溯源记录。BSD LinuxKPI 初始导入记录为
freewificam `57a7fb13`，只是历史来源。

CherryUSB 的 pin 在 BSP（`../cherryusb/`），不在本仓。

## 校验（在本仓根执行）

| 项 | 命令 | 期望 |
|---|---|---|
| 固件 hash | `tools/fetch-firmware.sh --check` | 与上表一致 |
| GPL 未提交 | `git ls-files external` | 空 |
| tracked GPL 仅在 `linuxkpi-gpl/` 与 `linux-wireless/` | `tools/check-license.sh` | PASS |
| 编译 census | `make kpi` / `make gpl` | 通过率/缺口进 run |

## LinuxKPI 树（仓内维护）

- `linuxkpi/`：214 个导入文件（182 个 BSD 头 + 2 个 first-party 无 SPDX 头 +
  Apache-lineage `skbuff_pool.h` + KPI body/`bus/usb.c`/`linuxkpi_usb.h`/
  `linuxkpi_nl80211_probe.c`/`include/linux80211/*`）加维护说明 README。
  初始导入为 freewificam `57a7fb13`；此前 `patches/linuxkpi/` 的三条改动已折叠进树。
- `linuxkpi-gpl/`：18 个 used-surface 裁剪 GPL 头、`COPYING`（GPL-2.0）和 README。
- `linux-wireless/`：完整 `net/wireless`、`net/mac80211`、`drivers/net/wireless/realtek/rtw88`
  目录，`lib/math/reciprocal_div.c`、`lib/crypto/aes.c` + `fips-aes.h`，编译所需
  76 个头闭包（`manifests/linux-wireless-headers.txt`），`COPYING` 和 README；
  仅编译 `manifests/linux-wireless.sources` + 芯片清单子集。
- 仍外置/拉取：固件（`external/firmware/`）和 CherryUSB（BSP 仓）；Linux 源码树
  不再需要。`external/` 整目录 gitignored。
- 许可边界：`linuxkpi/` 无 GPL；tracked GPL 只允许在 `linuxkpi-gpl/` 与
  `linux-wireless/`，由 `tools/check-license.sh` 约束。
