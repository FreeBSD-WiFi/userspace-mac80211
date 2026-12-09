# manifests/ — pin 与校验清单

> 汇总表；**每条 run 仍要写自己用的 pin**。换 pin 先改这里，再改 run。
> 本仓是独立 git 仓库；`external/` 永远不提交。

## 源码

| 组件 | 来源 | pin | 落点 | 许可 |
|---|---|---|---|---|
| Linux（cfg80211/mac80211/rtw88） | 本机 `../../linux-upstream` | `b98a1dfd4661670b9e16d9c74da43e0389ef7e62`（v7.3-rc2，2026-11-13） | `external/linux/` | GPL-2.0（rtw88 双许可） |
| rtw8822b 固件 | linux-firmware（kernel.org） | sha256 `a72da690597bfa99d8eb6fc2ab090d18d8ad92ac2befd35db1c9e3662d8d8418` | `external/firmware/rtw88/rtw8822b_fw.bin` | 厂商条款 |
| linuxkpi 基线 | `../project_rea_wcam/freewificam` | `fdceccb95dc85c70229709973ffcd150e643c7cd` | `linuxkpi/`（提交） | BSD-3-Clause |

CherryUSB 的 pin 在 BSP（`../cherryusb/`），不在本仓。
`linuxkpi` 的逐文件哈希在 `linuxkpi/PROVENANCE.md`，差异在 `linuxkpi/DIVERGENCES.md`。

## 校验（在本仓根执行）

| 项 | 命令 | 期望 |
|---|---|---|
| Linux pin | `tools/fetch-linux.sh --check` | 与上表一致 |
| 固件 hash | `tools/fetch-firmware.sh --check` | 与上表一致 |
| linuxkpi pin | `tools/import-linuxkpi.sh --check` | 与上表一致 |
| GPL 未提交 | `git ls-files external` | 空 |
| 许可边界 | `tools/check-license.sh` | PASS |
| 编译 census | `make census` | 通过率/缺口进 run |

## 抽取清单（拉取后核对）

- `net/wireless/`、`net/mac80211/`
- `include/net/cfg80211.h`、`include/net/mac80211.h`、`include/linux/ieee80211.h`
- `drivers/net/wireless/realtek/rtw88/`
- `arch/arm64/include/`（GPL TU 的 asm 头；linuxkpi 的 asm 头优先）
- `lib/`、`crypto/`（如有纯算法单元被闭包点名）

不复制整棵 Linux 树进 git；`external/` 整目录 gitignored。
