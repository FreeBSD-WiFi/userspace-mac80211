# RTL8189FTV (rtl8189fs) vendor line provenance

This directory holds the first-party GPL helper for the opt-in RTL8189FTV
(RTL8188F, SDIO) line (ADR-0015) and records where the vendor driver tree next
to it came from.  The driver is **not** a separate vendor subtree: it lives in
the in-tree Linux wireless tree at `../drivers/net/wireless/realtek/rtl8189fs/`.

## Imported driver tree

| Item | Value |
|---|---|
| Upstream | Linux `drivers/net/wireless/realtek/rtl8189fs/` |
| Pin | `b98a1dfd4661670b9e16d9c74da43e0389ef7e62` (Linux 7.3-rc2 fork, 2026-11-13; imported 2026-12-16) |
| Source used | the workspace's pinned `linux-upstream/drivers/net/wireless/realtek/rtl8189fs/` |
| Destination | `linux-wireless/drivers/net/wireless/realtek/rtl8189fs/` |
| Files | 533 regular files (the complete directory, including `Kbuild`, `Kconfig`, `Makefile`, `.github/` and helper scripts, kept for upstream fidelity; file modes preserved) |
| Local differences | **none — zero patches**; every file is byte-identical to the pin |
| Tree digest | `d63972fe704e41a0a936ccb905393947f9e4789327e9f5b3e635eceb24c2aee1` (command below) |
| Licence | GPL-2.0 (vendor GPL-2.0 file headers; `Kbuild`/`Kconfig` carry `SPDX-License-Identifier: GPL-2.0-only`) |

The tree is the in-tree Linux driver from the pin, not either older
`project_rea_wcam` vendor branch (`rtl8189ES_linux`, pin `13bbdbc`) and not the
RTOS-modified copy in `project_linux_wcam/freewificam` (12 files differ from the
pin).  The 533 files here match the pin's original import digests, and the 12
modified precedent files are deliberately absent.

Reproduce the digest:

```sh
cd linux-wireless/drivers/net/wireless/realtek/rtl8189fs
find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum | sha256sum
# d63972fe704e41a0a936ccb905393947f9e4789327e9f5b3e635eceb24c2aee1  -
```

## Compiled set and feature face

- **Sources**: `manifests/rtl8189fs.sources` lists the 131 driver TUs (relative
  to the `wifi-stack-rtos` root) in the in-tree `Kbuild`'s object-table order:
  127 non-MP units plus the four `CONFIG_MP_INCLUDED` units
  (`core/rtw_mp.c`, `os_dep/linux/ioctl_mp.c`, `hal/hal_mp.c`,
  `hal/phydm/phydm_mp.c`).  Every listed path exists in the import.  The set
  matches the real-cfg80211 precedent's `sources.mk` (131 unique entries) and
  the pin's `Kbuild` object table exactly.
- **Feature face**: `ports/rtl8189fs/driver_config.h` (first-party
  BSD-3-Clause, force-included in the rtl8189fs driver compile world only)
  pins the station face the precedent exercised in
  `rk3568-rtl8189fs-sta-wpa2` and `rk3568-rtl8189fs-throughput`:
  `CONFIG_RTL8188F`, `CONFIG_IOCTL_CFG80211`, `RTW_USE_CFG80211_STA_EVENT`,
  `CONFIG_CONCURRENT_MODE`, `CONFIG_MP_INCLUDED`, `CONFIG_POWER_SAVING`,
  `CONFIG_RTW_DEBUG`, `CONFIG_EFUSE_CONFIG_FILE`,
  `CONFIG_LOAD_PHY_PARA_FROM_FILE`, `CONFIG_RTW_NETIF_SG`; `CONFIG_AP_MODE`
  and `CONFIG_P2P` stay on as `autoconf.h` states them.  `CONFIG_PROC_DEBUG`,
  `CONFIG_WIFI_MONITOR`, `CONFIG_BR_EXT`, `CONFIG_TDLS` and
  `CONFIG_BT_COEXIST` stay off.  No `CONFIG_RTL8189FS_*` Kconfig symbols are
  referenced.
- **Include roots/flags** the driver world needs: the driver root
  (`-I .../rtl8189fs`), `.../rtl8189fs/include` (resolve `<drv_types.h>`,
  `<hal_data.h>` and the driver face's `#include <drv_conf.h>`),
  `.../rtl8189fs/platform`, `.../rtl8189fs/hal/phydm` and
  `.../rtl8189fs/hal/btc` (the last directory is absent here and harmless),
  plus the LinuxKPI/GPL overlay roots and `linux-wireless/include`.  The
  driver face also needs `RTW_LOG_LEVEL`, the two vendor search paths
  (`EFUSE_MAP_PATH`, `WIFIMAC_PATH`; referenced unconditionally, opened only
  if present) and `REALTEK_CONFIG_PATH`, which `driver_config.h` provides
  without `-D` flags.
- **Kbuild/Kconfig**: the imported `Kbuild`/`Kconfig` are the Linux in-tree
  build description and are retained as provenance; the RTOS build compiles
  from `manifests/rtl8189fs.sources` with `driver_config.h`, not from them.

## Embedded firmware

The firmware is compiled into the vendor source, not fetched as an
`external/firmware/` blob:

| Array (`hal/rtl8188f/hal8188f_fw.c`) | Length | In this face |
|---|---:|---|
| `array_mp_8188f_fw_nic` (`array_length_mp_8188f_fw_nic`) | **20,306 bytes** | compiled in (`DM_ODM_SUPPORT_TYPE 0x04` = `ODM_CE`; array starts line 2237) |
| `array_mp_8188f_fw_ap` | 17,630 bytes | compiled out (`CONFIG_AP_WOWLAN`/`ODM_AP` off) |
| `array_mp_8188f_fw_wowlan` | 24,530 bytes | compiled out (`CONFIG_WOWLAN` off) |

The compiled `hal8188f_fw.o` therefore carries the 20,306-byte NIC array plus
its `u32` length (20,312 bytes of data), under GPL-2.0 because it is part of
the driver source.

## First-party GPL helper

| File | SPDX | Origin |
|---|---|---|
| `ports/rtos/obs.c` | `GPL-2.0-only` | adapted from `project_linux_wcam/freewificam@57a7fb13`, `wireless-drivers/rtl8189fs/ports/rtos/obs.c` |
| `ports/rtos/rtl8189fs_diag.h` | `GPL-2.0-only` | adapted from the same precedent, `.../ports/rtos/rtl8189fs_diag.h` |

Both files include the GPL vendor headers, so they are GPL-2.0-only and live
under `linux-wireless/vendor/rtl8189fs/` (inside the tracked GPL area checked
by `tools/check-license.sh`).  Their code follows the precedent unchanged; the
adaptations are comment/target-wiring updates.  They are not among the 131
units in `manifests/rtl8189fs.sources`; the stack build compiles `ports/rtos/obs.c`
as an extra object in the same rtl8189fs driver flag world.

Exported, non-static symbols:

- `void rtl8189f_grp_privacy_fixup(void)` — the station group-key fix.  After
  a GTK install, if `securitypriv.binstallGrpkey == _TRUE` and
  `dot118021XGrpPrivacy` is still `_NO_PRIVACY_` on an 802.1X
  (`dot11AuthAlgrthm_8021X`) station, it sets
  `adapter->securitypriv.dot118021XGrpPrivacy = _AES_`.  `ports/hostap_nl80211.c`
  reaches it through a weak reference after a non-pairwise CCMP group key is
  installed in `lkpi_hostap_drv_set_key()`; images without this helper link
  unchanged.
- `rtl8189f_diag_get()`, `rtl8189f_sec_diag_get()`, `rtl8189f_ap_diag_get()` —
  scalar diagnostics of the vendor queues, security state and AP station table.

Dependencies: `obs.c` forward-declares and calls `lkpi_sdio_func()` from the
LinuxKPI SDIO engine (`linuxkpi/bus/sdio.c`); `sdio_get_drvdata()` comes from
`linuxkpi/include/linux/mmc/sdio_func.h` via `<drv_types.h>`.  Compiling
`obs.c` alone yields only expected external references (`lkpi_sdio_func`, the
vendor's lock/queue helpers, `rtw_get_stainfo`, `_rtw_memcpy`, `_rtw_memset`).

## Licence

The rtl8189fs driver tree is GPL-2.0 (`linux-wireless/COPYING` is the GPL-2.0
text); the first-party helper is GPL-2.0-only by inclusion of the vendor
headers.  Final distribution licensing is a user decision (ADR-0015); this
note records provenance and placement only.
