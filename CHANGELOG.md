# Changelog

All notable changes to this project are recorded here.  The format follows the
spirit of Keep a Changelog; versions are this project's own.  The GPL wireless
stack and driver are part of the repository and are not fetched.

## [Unreleased]

### Added

- First-party POSIX OSAL (`ports/posix/lkpi_os.c`, `lkpi_os.h`).
- Host AP runtime regression (`tests/host/hostap-runtime`).
- `tools/check-static.sh`, host-profile Kconfig generation and the
  `tools/ci.sh static|host|full` tiers.
- Host station TX aggregation hold (`--tx-agg-us`, default 500 microseconds):
  the rtw88 TX workqueue waits briefly before draining so frames collect in
  the mac80211 TXQ and mac80211 can merge them into A-MSDUs.  `0` restores
  immediate draining.

### Changed

- **Host-userspace only.**  The repository now builds the real
  `cfg80211`/`mac80211`/`rtw88` stack only as Linux and FreeBSD userspace
  programs.  The embedded-target image build, its RTOS OS layer, its lightweight
  network-stack bridge and its Rockchip/BSP adaptation were removed.
- **POSIX OSAL.**  A first-party OS abstraction in `ports/posix/` replaces the
  former CMSIS-RTOS2/OSA surface.  It is used by LinuxKPI, the host binaries and
  the station port.
- **Station and AP ports.**  The station runs upstream wpa_supplicant 2.12 with
  the first-party driver/runtime in `ports/wpa_lkpi/`; the AP runs upstream
  hostapd 2.12 with `ports/hostap/`.  Both use the TAP bridge in `host/`.
- **Build entry.**  `make` builds both host roles; `make check` runs the static
  gates, both builds and the host AP runtime regression.  Profiles are
  `host-sta` and `host-ap` with the host-only Kconfig options.
- **USB backend.**  `host/usb_libusb.c` is the only USB backend; the libusb
  seam contract is unchanged in shape.
- **Documentation.**  Architecture, build, configuration, testing, licence and
  pin documents describe the host-only tree.
- **LinuxKPI host-only cleanup.**  Removed the remaining target spinlock,
  message-queue workqueue, target-era join-trace/high-priority diagnostics
  and target stack-size attribute from `linuxkpi/`; renamed the platform stub
  file and the skb-pool hook guard, and reworded target-era comments.  Host
  behavior is unchanged; the FreeBSD multiply/divide fallback, skb-pool hooks,
  errno branches and POSIX OSAL queue/critical-section APIs remain.
- **rtw88 USB TX buffer host-port delta.**  The host build raises
  `RTW_USB_MAX_XMITBUF_SZ` in the imported rtw88 tree from upstream's 20 KiB to
  40 KiB; the RTL8822B `usb_tx_agg_desc_num` stays at its three-descriptor
  HalMAC limit.  In the DTrace upload counts, average driver frames per USB TX
  transfer rose from 1.22 to 2.36 with the 20 to 32 KiB change; at 128 streams
  the 32 to 40 KiB change measured 2.39 to 2.45.  The AP/TCP-limited peak did
  not change: with `--ba-mode always` the largest 15 s aggregate upload
  observed was 234 Mbit/s receiver with 128 TCP streams, while single-stream
  upload remained around 53-56 Mbit/s.  This is the first recorded host-port
  delta to `linux-wireless/`; see
  `linux-wireless/README.md` and `docs/PATCH-POLICY.md`.

### Removed

- The embedded-target build entry, image profiles, cases and tooling.
- The FreeRTOS and lwIP integration, the CMSIS-RTOS2 compatibility layer and
  its OSA/FreeRTOS glue.
- The Rockchip/BSP adaptation, the CherryUSB direct backend, the SDIO engine
  and the `rtl8189fs` SDIO line.
- The former NXP `wpa_supplicant-rtos` tree.

### Fixed

- Station port: defer the optional pairwise `KEY_FLAG_NEXT` pre-install from
  upstream wpa_supplicant 2.12.  Installing it as a full pairwise key caused the
  AP to time out the 4-way handshake (reason 15); 2.4 GHz and 5 GHz association
  now completes and stays up.
- LinuxKPI skb geometry operations now accept a validated `frag_list` A-MSDU
  head.  CCMP TX on an aggregated frame pushes its header onto a non-linear
  skb; the pool previously refused that operation and the following `memmove`
  could fault.  Host A-MSDU aggregation now completes without that refusal.
