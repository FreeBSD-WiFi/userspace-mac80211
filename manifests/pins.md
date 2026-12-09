# manifests/ — pin 与校验清单

> 汇总表；**每条 run 仍要写自己用的 pin**。换 pin 先改这里，再改 run。
> 本仓是独立 git 仓库；`external/` 永远不提交。

## 源码

| 组件 | 来源 | pin | 落点 | 许可 |
|---|---|---|---|---|
| Linux（cfg80211/mac80211/rtw88） | 本机 `../../linux-upstream` | `b98a1dfd`（v7.3-rc2，2026-11-13） | `external/linux/` | GPL-2.0（rtw88 双许可） |
| rtw8822b 固件 | linux-firmware | 取时记录 commit | `external/firmware/` | 厂商条款 |

CherryUSB 的 pin 在 BSP（`../cherryusb/`），不在本仓。

## 校验（在本仓根执行）

| 项 | 命令 | 期望 |
|---|---|---|
| Linux pin | `git -C external/linux rev-parse --short HEAD` | 与上表一致（或 run 记录） |
| GPL 未提交 | `git ls-files external` | 空 |
| 补丁 | `git -C external/linux apply --check patches/*.patch` | 全过 |
| 固件 hash | `sha256sum external/firmware/rtw8822b_fw.bin` | 进 run 的 `sha256.txt` |

## 抽取清单（拉取后核对）

- `net/wireless/`、`net/mac80211/`
- `include/net/cfg80211.h`、`include/net/mac80211.h`、`include/linux/ieee80211.h`
- `drivers/net/wireless/realtek/rtw88/`

不复制整棵 Linux 树进 git；`external/` 整目录 gitignored。
