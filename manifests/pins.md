# manifests/ — pin 与校验清单

> 汇总表；**每条 run 仍要写自己用的 pin**。换 pin 先改这里，再改 run。
> 本仓是独立 git 仓库；`external/` 永远不提交。

## 源码

| 组件 | 来源 | pin | 落点 | 许可 |
|---|---|---|---|---|
| Linux（cfg80211/mac80211/rtw88/GPL 头） | 本机 `../../linux-upstream` | `b98a1dfd4661670b9e16d9c74da43e0389ef7e62`（v7.3-rc2，2026-11-13） | `external/linux/` | GPL-2.0（rtw88 双许可） |
| LinuxKPI 兼容层（BSD 抽取） | `../../../project_linux_wcam/freewificam` | `57a7fb1307bb`（`linux-dev`；栈 import pin `63a2a8ab9cd3` 只作来源说明） | `external/linuxkpi/` | BSD-3/Apache/MIT（按 SPDX） |
| GPL used-surface overlay | 同上 `components/liblinux80211` | `57a7fb1307bb` | `external/linuxkpi-gpl/` | GPL-2.0（18 个裁剪头） |
| libusb 后端行为参考 | `../../../project_openipc_wcam/userspace-wifi-hal` | `282837bff1dd` | 只读参考，不构建 | BSD-3 |
| rtw8822b 固件 | linux-firmware（kernel.org） | sha256 `a72da690597bfa99d8eb6fc2ab090d18d8ad92ac2befd35db1c9e3662d8d8418` | `external/firmware/rtw88/rtw8822b_fw.bin` | 厂商条款 |
| rtw8821c 固件 | linux-firmware（kernel.org） | sha256 `2ef409bc418549fcf294061dd0cae1fc22fd9da79b60524950b25de18732f3f0`，139472 B | `external/firmware/rtw88/rtw8821c_fw.bin` | 厂商条款 |

CherryUSB 的 pin 在 BSP（`../cherryusb/`），不在本仓。
LinuxKPI 的逐文件处置在 `linuxkpi.tsv`；GPL 头不落盘，由 `LINUX_KERNEL_DIR/include` 提供。

## 校验（在本仓根执行）

| 项 | 命令 | 期望 |
|---|---|---|
| Linux pin | `tools/fetch-linux.sh --check` | 与上表一致 |
| LinuxKPI pin/抽取 | `tools/fetch-linuxkpi.sh --check` | 与上表一致；BSD 树无 GPL；18 头 overlay 哈希一致 |
| 固件 hash | `tools/fetch-firmware.sh --check` | 与上表一致 |
| GPL 未提交 | `git ls-files external` | 空 |
| tracked 无 GPL | `tools/check-license.sh` | PASS |
| 编译 census | `make kpi` / `make gpl` | 通过率/缺口进 run |

## 抽取清单（拉取后核对）

- `external/linuxkpi/`：214 个 import（182 个 BSD 头 + 2 个 first-party 无 SPDX 头 +
  Apache-lineage `skbuff_pool.h` + KPI body/`bus/usb.c`/`linuxkpi_usb.h`/
  `linuxkpi_nl80211_probe.c`/`include/linux80211/*`）。
- `external/linuxkpi-gpl/`：18 个 used-surface 裁剪 GPL 头；其余 58 个 GPL 头与
  `b98a1dfd` 逐字节相同，由 `external/linux/` 提供。
- 不抽取：`stack/`（GPL）、76 个 GPL 头、`hostap/`、`ports/freebsd/`、`ports/pci-rk3568/`、
  `ports/usb-cherryusb/`（CherryUSB 专用，libusb 版本由本仓 `ports/libusb/` 提供）、
  `fw/` 固件 blob。
- 无 SPDX 文件默认外置；只有 `include/linux/device.h`、`include/linux/sysfs.h`（first-party）
  与 `skbuff/skbuff_pool.h`（Apache-2.0 lineage，有书面来源）以 manifest 记录许可后导入。

`external/` 整目录 gitignored；不复制整棵 Linux 树进 git。
