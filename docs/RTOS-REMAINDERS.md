# RTOS and embedded-target cleanup record

Cleanup date: 2026-12-27
Branch: `linux-userspace-mac80211`
Base at cleanup: `0b61750`
This record is committed with the host-only refactor and cleanup.

This record covers the cleanup of the removed embedded target: the Rockchip
RK3568 image, FreeRTOS and CMSIS-RTOS2, lwIP, the CherryUSB and SDIO BSP, the
NXP wpa_supplicant-rtos tree, and target applications and profiles.  The
POSIX/FreeBSD userspace adaptation in `ports/posix`, `ports/netdev` and
`host/` was outside the cleanup scope.

## 1. Removed from the current source

- The `LKPI_USERSPACE` target/host switch was removed from
  [host/Makefile](../host/Makefile),
  [linuxkpi/linuxkpi_core.c](../linuxkpi/linuxkpi_core.c) and
  [linuxkpi/linuxkpi_core.h](../linuxkpi/linuxkpi_core.h).  The host
  implementation is now the only spinlock and workqueue implementation.
- Removed target-only code from [linuxkpi/linuxkpi_core.c](../linuxkpi/linuxkpi_core.c):
  - the target spinlock branch and `lkpi_os_critical_enter/exit` path;
  - the target message-queue workqueue worker, queue insertion, depth
    reporting, allocation and destroy paths, plus `lkpi_os_queue_t mq`;
  - the target queue and critical-section calls in workqueue statistics.
- Removed target-only definitions from [linuxkpi/linuxkpi_core.h](../linuxkpi/linuxkpi_core.h):
  - the `_daif` spinlock layout and target `spin_lock_init`;
  - the stale `osThreadState_t` field comment;
  - the `lkpi_wq_current_work_func()` declaration.
- Removed target-era diagnostics and attributes:
  - `LKPI_JOIN_TRACE` and `CONFIG_LKPI_WQ_TRACE`, including the
    `lkpi_wq_current_work_func()` helper and the stuck-lock, completion and
    flush probes;
  - `CONFIG_LKPI_WQ_FORCE_HIGHPRI` and its `LKPI_OS_PRIORITY_REALTIME` override;
  - `LKPI_WQ_STACK_SIZE` and the workqueue thread `stack_size` assignment.
- Renamed target-named host-active pieces:
  - `linuxkpi/linuxkpi_platform_target.c` is now
    [linuxkpi/linuxkpi_platform_stubs.c](../linuxkpi/linuxkpi_platform_stubs.c);
  - `LKPI_SKB_POOL_NO_TARGET_HOOKS` is now
    `LKPI_SKB_POOL_NO_DEFAULT_HOOKS` in
    [skbuff_pool.c](../linuxkpi/skbuff/skbuff_pool.c) and
    [skbuff_pool.h](../linuxkpi/skbuff/skbuff_pool.h).
- Reworded target-era comments in
  [linuxkpi_compat.c](../linuxkpi/linuxkpi_compat.c),
  [fw_registry.c](../linuxkpi/fw_registry.c),
  [linux/firmware.h](../linuxkpi/include/linux/firmware.h),
  [linux/errno.h](../linuxkpi/include/linux/errno.h),
  [linux/signal.h](../linuxkpi/include/linux/signal.h),
  [linux/types.h](../linuxkpi/include/linux/types.h),
  [u64_stats_sync.h](../linuxkpi-gpl/include/linux/u64_stats_sync.h),
  [cache.h](../ports/gpl-shim/include/linux/cache.h),
  [skbuff.h](../ports/gpl-shim/include/linux/skbuff.h),
  [bus/usb.c](../linuxkpi/bus/usb.c),
  [linuxkpi/README.md](../linuxkpi/README.md) and
  [docs/CONFIGURATION.md](CONFIGURATION.md).

## 2. Host-active code kept deliberately

These are target-derived or target-named, but the host build uses them.  They
were not deleted:

- [linuxkpi/linuxkpi_platform_stubs.c](../linuxkpi/linuxkpi_platform_stubs.c):
  the host debugfs and hex-dump stubs; only the name and comments changed.
- [linuxkpi/skbuff/skbuff_pool.c](../linuxkpi/skbuff/skbuff_pool.c) target
  hooks: they are the active host default definitions; the guard is only
  renamed.
- [linuxkpi/linuxkpi_compat.c](../linuxkpi/linuxkpi_compat.c): the 32-bit
  multiply/divide fallback is the active FreeBSD path because its guard uses
  `!defined(__FreeBSD__)`.
- [linuxkpi/include/linux/errno.h](../linuxkpi/include/linux/errno.h): the
  non-`__linux__` branch is active on FreeBSD.
- [linuxkpi/fw_registry.c](../linuxkpi/fw_registry.c) and
  [linux/firmware.h](../linuxkpi/include/linux/firmware.h): the registry is
  live; the host loader populates it from the firmware file at probe time.
- `ports/posix`, `ports/netdev`, `ports/wpa_lkpi`, `ports/hostap`, the current
  `third-party/wpa_supplicant` and `third-party/hostapd`, `linuxkpi-gpl` and
  `linux-wireless` remain the current host adaptation, GPL headers and
  upstream wireless stack.

## 3. Old target tree removed by this change

The old target tree was deleted during the host-only refactor and is removed
by the commit that carries this record.  The table below records the 1632
legacy target paths; the rename of the old tracked platform stub file adds one
more removed path (its replacement,
[linuxkpi_platform_stubs.c](../linuxkpi/linuxkpi_platform_stubs.c), is added
in the same change).  None of the removed paths remains in the tree, and no
current build or CI path refers to them.

| Group | Removed paths | Files |
|---|---|---:|
| Target applications | `apps/wifi-8189/`, `apps/wifi-ap/`, `apps/wifi-fullscan/`, `apps/wifi-join/`, `apps/wifi-probe/`, `apps/wifi-scan/`, `apps/wifi-tput/` | 33 |
| Target profiles | `configs/rk3568-*`, `configs/profiles.tsv`, `configs/LEVERS.tsv` | 43 |
| FreeRTOS/CMSIS and lwIP glue | `ports/freertos/`, `ports/posix/cmsis2.c`, `ports/posix/include/os/cmsis2/`, `host/osa_posix.c`, `host/lwip_shim.c`, `host/include/lwip/`, `host/include/fsl_os_abstraction.h`, `tests/host/libusb-backend/`, `ports/netdev/lkpinetif_case.c`, `ports/netdev/lkpinetif_lwip.c` | 28 |
| RTOS-era USB and board backends | `ports/libusb/`, `ports/sdio/`, `ports/usb-cherryusb/` | 12 |
| Target transports and vendor driver | `linuxkpi/bus/sdio.c`, `linuxkpi/bus/sdio_be.c`, `linuxkpi/bus/linuxkpi_sdio.h`; `linuxkpi/include/linux/mmc/`; `linuxkpi/include/linux/device-id/sdio.h`; target-era `linuxkpi/include/linux80211/` headers; `ports/rtl8189fs/`; `linux-wireless/drivers/net/wireless/realtek/rtl8189fs/`; `linux-wireless/vendor/rtl8189fs/` | 556 |
| RTOS supplicant | `third-party/wpa_supplicant-rtos/` | 911 |
| Target NXP hostap port | old files under `ports/hostap/` (17 files, including `osa_lkpi.c`, `netif_lkpi.c`, `l2_packet_lkpi.c`, and the `fsl_*`/`hostap_*` headers) plus `ports/hostap_rx_census.c` | 18 |
| Old target build/tooling | `make.rtos`, `manifests/build-defs-rtos.h`, `manifests/rtl8189fs.sources`, `manifests/hostap-sources.mk`, `manifests/undefined.allow*`; target scripts `tools/build-image.sh`, `tools/census.py`, `tools/check-image.sh`, `tools/check-no-d.sh`, `tools/check-nxp-hostap.sh`, `tools/gen-firmware-blob.py`, `tools/gen-firmware.py`, `tools/gen-sta-psk.sh`, `tools/build/check-*-coverage.py`, `tools/build/profile-map.py` | 22 |
| Old target documentation | `docs/ARCHIVE-ARMS.md`, `docs/CONSOLE-EVIDENCE.md`, `docs/HISTORY.md`, `docs/LOGGING.md`, `docs/PROFILE-MAP.md` | 5 |
| Target-era LinuxKPI helpers | `linuxkpi/linuxkpi_wext.c`, `linuxkpi/lkpi_tcp_trace.c`, `linuxkpi/lkpi_tcp_trace.h`, `ports/linuxkpi-overlay/include/linux/types.h` | 4 |
| **Total** | | **1632** |

The extra removed path is the old `linuxkpi/linuxkpi_platform_target.c` path
renamed in section 1.

The old target NXP hostap port is distinct from the current host AP port files
in `ports/hostap/`; only the old tracked files were removed.

## 4. Follow-ups

- The POSIX OSAL queue and critical-section APIs are no longer called from
  LinuxKPI; they remain in `ports/posix/` because the POSIX adaptation was
  outside this cleanup scope.  `LKPI_OS_PRIORITY_REALTIME` is also now unused
  by LinuxKPI.  They can be removed in a separate POSIX cleanup.
- `stack_free` in `struct lkpi_wq_census` now reports the OSAL's requested
  stack size, which is zero because the target-era stack-size attribute is
  gone.  The field is retained for the host census structure.
- The old target paths and the platform stub rename are part of the same
  commit as this record.
- Historical design notes in the shared LinuxKPI headers that mention the
  former development board, newlib or earlier bench measurements are
  documentation only and were left intact; they are not a build path.

## 5. Verification

```sh
# No current build flag or target branch defines this switch
rg -n 'LKPI_USERSPACE|LKPI_JOIN_TRACE|LKPI_WQ_STACK_SIZE|LKPI_WQ_FORCE_HIGHPRI' \
  host linuxkpi

# No target-only integer/queue/critical-section code remains in LinuxKPI
rg -n '_daif|lkpi_os_queue_|lkpi_os_critical_|osThreadState_t' linuxkpi

# No target-named file or skb hook guard remains
rg -n 'linuxkpi_platform_target|LKPI_SKB_POOL_NO_TARGET_HOOKS' host linuxkpi

# No legacy target paths remain tracked
git ls-files | rg '^(apps/|configs/rk3568|ports/(freertos|libusb|sdio|usb-cherryusb|rtl8189fs)/|third-party/wpa_supplicant-rtos/|make\.rtos$|linux-wireless/.*/rtl8189fs/)'
```

The cleanup was verified on 2026-12-27: `tools/ci.sh static` passed and
`tools/ci.sh host` passed (both host roles and the host AP runtime
regression).
