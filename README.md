# wifi-stack-rtos

FreeRTOS 上的 Linux 无线栈集成层，**独立 git 仓库**。它与上游 `../cherryusb/`
**并行**，由 BSP `../`（`cherryusb_rk3568`）消费；GPL 源码按 pin 拉取、不提交。

- BSP：`../README.md`
- 源码模型（外部 pin/稀疏检出/源码清单/头策略/补丁）：[`../../docs/GPL-SOURCES.md`](../../docs/GPL-SOURCES.md)
- 目标与判据：[`../../docs/TARGETS.md`](../../docs/TARGETS.md)
- 上游/许可边界：[`../../docs/UPSTREAM.md`](../../docs/UPSTREAM.md)

## 布局

```
wifi-stack-rtos/          # 本仓（独立 git）
  linuxkpi/               Linux API 面（BSD-3，提交）
  ports/                  薄适配（提交）：mac80211↔linuxkpi、rtw88↔libusb、netdev↔lwIP
  patches/                对拉取源码的补丁（提交）
  manifests/              pin、hash、源码清单（提交）
  external/               按 pin 拉取的 GPL 源码（gitignored，不提交）
```

## 边界

| 谁 | 在哪 | 提交 | 许可 |
|---|---|---|---|
| linuxkpi | `linuxkpi/` | 是 | BSD-3-Clause |
| 适配层 | `ports/` | 是 | BSD-3-Clause |
| 补丁 | `patches/` | 是 | 跟随被补丁文件 |
| mac80211/cfg80211 | `external/linux/net/` | **否** | GPL-2.0 |
| rtw88 | `external/linux/drivers/.../rtw88/` | **否** | GPL-2.0 OR BSD-3 |
| 固件 blob | `external/firmware/` | **否** | 厂商条款 |

硬门（在本仓内跑）：`git ls-files external` 必须为空；`linuxkpi/` 与 `ports/` 里不出现
GPL 头或从 GPL 源码抄来的结构体/宏。

## 源码 pin

| 组件 | 来源 | pin | 落点 |
|---|---|---|---|
| Linux（含 cfg80211/mac80211/rtw88） | 本机 `../../linux-upstream` 或远端 | `b98a1dfd4661`（v7.3-rc2） | `external/linux/` |
| rtw8822b 固件 | linux-firmware（kernel.org） | sha256 `a72da690…` | `external/firmware/` |

CherryUSB 的 pin 属于 BSP（`../cherryusb/`），不在本仓。每条 run 写自己用的 pin；
`manifests/pins.md` 是汇总。

## 构建顺序（S4 起）

1. `linuxkpi/`（BSD 域）→ 目标文件；BSD 域的 include 路径**不含** `external/linux/include`。
2. `external/linux` 的 `net/wireless` + `net/mac80211`（GPL 域）→ 目标文件（C0 闭包）。
3. `external/linux/.../rtw88` + `ports/rtw88`（GPL 域）→ 目标文件。
4. 本仓 `tools/build-image.sh` 调 BSP 的 `PROFILE=rk3568-itx-wifi-bsp` 导出
   `libbsp.a`/flags，再链成 `build/rtos.bin`（ADR-0003：最终链接在栈侧）。

**C0 判据**：链接成功，`nm -u` 只剩清单里的待补符号；清单进 `runs/stack/`。

### 当前状态（S4.0，2026-12-09）

- 外部树 `b98a1dfd`、固件 `a72da690…` 已取回并由 `tools/fetch-*.sh --check` 校验。
- linuxkpi 基线（`fdceccb9`）已导入；许可门过；86 TU 清单冻结。
- 首次 census：BSD 8/8，GPL 0/78；缺口分类见
  `../../runs/stack/2026-12-09-s4-foundation/RUN.md`。
- 尚未上板；C0 链接未跑。

```sh
tools/fetch-linux.sh --check
tools/fetch-firmware.sh --check
tools/import-linuxkpi.sh --check
make check          # 许可门 + 清单
make census         # 逐 TU 编译，写 build/census/summary.{md,json}

# 内核树可指定任意完整 checkout（默认 external/linux）
make LINUX_KERNEL_DIR=/path/to/linux check
make LINUX_KERNEL_DIR=/path/to/linux census
```

GPL 源文件和真头都从 `LINUX_KERNEL_DIR` 取；linuxkpi 头按 `docs/GPL-SOURCES.md` §4
遮蔽内核头（OS 替换面），不是把整棵内核头替换掉。把内核头整体前置的 kernel-first
试验在 2026-12-09 做过，停在同名类型/宏重复定义，代码已回退；记录见
`../../runs/stack/2026-12-09-s4-kernel-dir/RUN.md`。

## 不要做

- 不在 `external/` 里改文件（补丁进 `patches/`，构建时按顺序应用）。
- 不把 `external/` 的源码复制进 `linuxkpi/` 来"省一个 include"。
- 不在驱动里加 `#ifdef RTOS`；缺口补在 linuxkpi 或 ports。
- 不把本仓嵌进 BSP 的 git 历史；BSP 通过相对路径/子模块引用本仓。
