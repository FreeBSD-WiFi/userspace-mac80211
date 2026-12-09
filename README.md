# wifi-stack-rtos

FreeRTOS 上的 **libusb 接口**与 S4 无线接入层，**独立 git 仓库**。它与上游
`../cherryusb/` 并行，由 BSP `../`（`cherryusb_rk3568`）消费。

- BSP：`../README.md`
- 现行边界（2026-12-10）：[`../../docs/decisions/0005-libusb-boundary.md`](../../docs/decisions/0005-libusb-boundary.md)
- 源码模型（历史 + 现行摘要）：[`../../docs/GPL-SOURCES.md`](../../docs/GPL-SOURCES.md)
- 目标与判据：[`../../docs/TARGETS.md`](../../docs/TARGETS.md)

## 这个仓提供什么

**稳定契约是 libusb 接缝**：`lkpi_usb_be_ops`（submit / kill / control + completion）
与 BSP 的 `libusb` API。LinuxKPI 兼容层是随内核 pin 变化的 BSD-3 外部依赖，不是本仓
产品；GPL 的 cfg80211/mac80211/rtw88 也不在本仓。

```
GPL 域（external/linux@b98a1dfd，gitignored）
  cfg80211 + mac80211 + rtw88
        │ Linux API
BSD 兼容层（external/linuxkpi@57a7fb13，只抽 BSD，gitignored）
  KPI core/netdev/skb + USB 引擎 bus/usb.c
        │ lkpi_usb_be_ops（稳定契约）
libusb 接口（本仓，BSD-3）
  ports/libusb/lkpi_usb_libusb.c   后端
  ports/libusb/lkpi_usbh_libusb.c  class hook（枚举/claim/建 Linux 设备/probe）
        │ libusb API
BSP libusb（cherryusb/platform/libusb，Apache-2.0）
  → CherryUSB usbh → DWC3 xHCI / EHCI
```

## 布局

```
wifi-stack-rtos/          # 本仓（独立 git）
  ports/libusb/           libusb 后端 + class hook（提交，BSD-3）
  ports/freertos/         OS 胶水（提交，BSD-3）
  apps/wifi-scan/         S4 scan 用例（提交，BSD-3）
  tests/host/libusb-backend/  host 测试（提交）
  linuxkpi-overlay/       BSD face 补丁/替代头（提交，BSD-3）
  patches/linuxkpi/       BSD 补丁（提交，BSD-3）
  manifests/              pin、源码清单、许可分类（提交）
  tools/                  fetch/split/census/license/closure（提交）
  external/linux/         GPL 栈/驱动/GPL 头（gitignored）
  external/linuxkpi/      BSD-3 兼容层抽取（gitignored）
  external/linuxkpi-gpl/  18 头 GPL used-surface overlay（gitignored）
```

旧 `linuxkpi/`（`project_rea_wcam/freewificam@fdceccb9` 的 net80211 线 face）只作历史；
G1 后从当前树移除，不再参与 S4 构建。

## 边界

| 谁 | 在哪 | 提交 | 许可 |
|---|---|---|---|
| libusb 后端/class hook | `ports/libusb/` | 是 | BSD-3-Clause |
| OS 胶水 / app / 测试 | `ports/freertos/`、`apps/`、`tests/` | 是 | BSD-3-Clause |
| BSD face 适配 | `linuxkpi-overlay/`、`patches/linuxkpi/` | 是 | BSD-3-Clause |
| LinuxKPI 兼容层 | `external/linuxkpi/` | **否** | BSD-3/Apache/MIT（抽取时按 SPDX） |
| GPL used-surface overlay | `external/linuxkpi-gpl/` | **否** | GPL-2.0（18 个裁剪头） |
| cfg80211/mac80211 | `external/linux/net/` | **否** | GPL-2.0 |
| rtw88 | `external/linux/drivers/.../rtw88/` | **否** | GPL-2.0 OR BSD-3 |
| GPL 头 | `external/linux/include/` | **否** | GPL-2.0 |
| 固件 blob | `external/firmware/` | **否** | 厂商条款 |

硬门（在本仓内跑）：`git ls-files external` 必须为空；tracked 文件不得出现 GPL SPDX；
`external/linuxkpi` 不得含 GPL 头；GPL 源码/头零补丁。

## 源码 pin

| 组件 | 来源 | pin | 落点 |
|---|---|---|---|
| Linux（cfg80211/mac80211/rtw88/GPL 头） | 本机 `../../linux-upstream` 或远端 | `b98a1dfd4661`（v7.3-rc2） | `external/linux/` |
| LinuxKPI 兼容层（BSD 抽取） | `../../../project_linux_wcam/freewificam` | `57a7fb1307bb`（`linux-dev`） | `external/linuxkpi/` |
| GPL used-surface overlay | 同上 `components/liblinux80211` | `57a7fb1307bb` | `external/linuxkpi-gpl/` |
| 栈 import 来源说明 | 同上 `components/liblinux80211/stack/IMPORT.tsv` | `63a2a8ab9cd3` | 只读对照 |
| libusb 后端行为参考 | `../../../project_openipc_wcam/userspace-wifi-hal` | `282837b` | 只读参考 |
| rtw8822b 固件 | linux-firmware（kernel.org） | sha256 `a72da690…` | `external/firmware/` |

每条 run 写自己用的 pin；`manifests/pins.md` 是汇总。

## 构建顺序（S4 起）

1. `tools/fetch-linux.sh` + `tools/fetch-linuxkpi.sh` 物化两个外部树。
2. `make kpi`（BSD 源码）——吃 `external/linuxkpi/include`、`external/linuxkpi-gpl/include`
   与 BSP CMSIS2；18 头 overlay 补 used-surface，`-idirafter` 补其余 GPL 头。
3. `make gpl`（GPL 域）——`cfg80211` + `mac80211` + `rtw88` + `linuxkpi_nl80211_probe.c`
   + `ports/libusb`；face 在前，`-idirafter $(LINUX)/include` 只补 GPL 头。
4. `tools/build-image.sh` 调 BSP `PROFILE=rk3568-itx-wifi-bsp lib`，再链
   `libbsp.a` + KPI + GPL 对象成 `build/rtos.bin`（ADR-0003/0005：最终链接在栈侧）。

**C0 判据**：链接成功，`nm -u` 只剩 `manifests/undefined.allow` 的待补符号；清单进
`runs/stack/`。

### 当前状态（2026-12-10，Phase 0）

- 现行边界 ADR-0005 已落地；Phase 0 正在做 BSD 抽取清单与许可门。
- 旧 S4.0 基线（`fdceccb9` 的 linuxkpi、86 TU 清单、首次 census 8/86）保留在
  `runs/stack/2026-12-09-s4-foundation/RUN.md` 与 git 历史，不再是本轮基线。
- 新基线尚未编译；C0 与板上 E2–E7 都未验证。

```sh
tools/fetch-linux.sh --check
tools/fetch-linuxkpi.sh --check
tools/check-license.sh
make kpi
make gpl
```

## 不要做

- 不把 `external/linux` 或 `external/linuxkpi` 提交进任何一方 git。
- 不把 GPL 头/源码抄进 `linuxkpi-overlay/`、`ports/` 或 `patches/`。
- 不回到 kernel-first include overlay；不整体前置内核头。
- 不走用户态工程的"直接 `rtw_usb_probe`"旁路；必须走 Linux `usb_driver` probe。
- 不用 `linuxkpi_80211`/`cfg80211` 替身替代真栈。
- 不在 `external/` 里改文件；GPL 源零补丁，BSD 适配进 overlay/patches。
