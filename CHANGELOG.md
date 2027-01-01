# Changelog

All notable changes to this project are recorded here.  The format follows the
spirit of Keep a Changelog; versions are this project's own.  The GPL wireless
core and driver are tracked as history submodules and are not fetched as
tarballs.

## [Unreleased]

### Added

- **Standard station architecture.**  The station role now builds the standard
  upstream `wpa_supplicant` 2.12 executable (upstream `main()`,
  `wpa_supplicant.conf` file backend, Unix `ctrl_iface`, upstream `eloop`) and
  the matching `wpa_cli` 2.12 executable.  The public control and
  configuration surfaces are the standard wpa_supplicant ones.  The `lkpi`
  `wpa_driver_ops` drives cfg80211 through a private three-socket Unix link
  served by `wifi-host`: a synchronous control socket
  (`/var/run/wifi-host-control.sock`), an asynchronous event socket
  (`/var/run/wifi-host-event.sock`) and an EAPOL data socket
  (`/var/run/wifi-host-eapol.sock`).  `wpa_supplicant` selects the paths with
  the standard `driver_param` string or `WIFI_HOST_*_SOCKET` environment
  variables; `wifi-host` selects them with `--control-socket`,
  `--event-socket` and `--eapol-socket`.
- **Event-driven driver path.**  `wifi-host` wraps cfg80211 scan-done,
  association result, authentication/association timeout and deauthentication
  callbacks and pushes them as asynchronous `wpa_supplicant_event()` events.
  `scan2` and `associate` no longer block; `get_scan_results2` enumerates the
  complete cfg80211 BSS table.  `set_operstate(1)` at `WPA_COMPLETED` remains
  the READY signal that lets the host raise its TAP.
- **Station link regression** (`tests/host/sta-link`): the real socket server
  and supplicant client against a stub cfg80211 seam, covering the event
  channel, full scan results, EAPOL RX/TX, keys, READY and reconnect with no
  radio or root.
- **Standard station regression** (`tests/host/wpa-standard`): the real
  `wpa_supplicant` and `wpa_cli` binaries against a fake host over a standard
  config file and ctrl_iface, covering scan-done/association events, local and
  remote disconnects, READY and `save_config`.
- **5 GHz split-station bench.**  The split standard station completed a
  WPA2-PSK association on a 5 GHz link with an RTL8822BU adapter and
  60-second iperf3 runs on FreeBSD 15.1; the link stayed up at 5200 MHz.  The
  32-stream and 16-stream upload runs measured 70.6 and 62.2 Mbit/s at the
  receiver, and the 16-stream
  reverse run measured 82.2 Mbit/s.  A 32-stream reverse attempt failed during
  iperf3 reverse-stream setup after 11 streams; 8- and 16-stream reverse probes
  succeeded.  The same-run wired reference was 97-99 Mbit/s at the receiver.
  See [`docs/TESTING.md`](docs/TESTING.md) for run identity and the remaining
  coverage limits.
- First-party POSIX OSAL (`ports/posix/lkpi_os.c`, `lkpi_os.h`).
- Host AP runtime regression (`tests/host/hostap-runtime`).
- `tools/check-static.sh`, host-profile Kconfig generation and the
  `tools/ci.sh static|host|full` tiers.
- Host station TX aggregation hold (`--tx-agg-us`, default 500 microseconds):
  the rtw88 TX workqueue waits briefly before draining so frames collect in
  the mac80211 TXQ and mac80211 can merge them into A-MSDUs.  `0` restores
  immediate draining.
- **RTL8822BU/RTL8821CU LED support.**  `CONFIG_MAC80211_LEDS` and
  `CONFIG_RTW88_LEDS` are now built.  A first-party LinuxKPI LED class/trigger
  service binds the rtw88 LED class device to mac80211's throughput trigger:
  the LED is solid on while the radio is active and the link is idle, blinks
  with traffic, and turns off when the trigger is stopped.  LED brightness
  updates run on a dedicated LED workqueue because the rtw88 callback performs
  USB register I/O.
- **OSAL timer regression** (`tests/host/lkpi-timer`): one-shot expiry,
  self-rearm from the callback, stop/restart, delete-sync against a live
  callback and repeated create/delete cycles, without a radio.
- **Station A/B supervisor and local cutover runbook.**  The host deployment
  now has a `wifi_ab` service that owns `wifi-host`, `wpa_supplicant` and
  `dhclient` for one immutable release at a time, keeps the committed A
  release as the fallback, probes startup/DHCP/gateway health, and rolls back
  B automatically.  The legacy `wifi_station` service remains as the boot
  fallback and defers to the manager while it is active.  The staging,
  fake-component, preflight and detached cutover helpers are under
  `deploy/freebsd/wifi-station-ab/`, with the operator procedure in
  `docs/WIFI-STATION-AB.md`.  The first cutover committed `B-20270101` and
  retained `A-20261230` as the previous release.

### Changed

- **Linux wireless submodules and loadable drivers.**  The Linux wireless core
  is a history submodule at `linux-wireless/` with the rtw88 driver as a
  nested submodule at `linux-wireless/drivers/`.  The driver is compiled
  separately as a per-driver shared object under `build/<host-build>/drivers/`
  and loaded at runtime; future drivers can be added as additional modules.
  The imported sources are not clang-formatted.
- **Host-userspace only.**  The repository now builds the real
  `cfg80211`/`mac80211`/`rtw88` stack only as Linux and FreeBSD userspace
  programs.  The embedded-target image build, its RTOS OS layer, its lightweight
  network-stack bridge and its Rockchip/BSP adaptation were removed.
- **Vendor repositories.**  `wpa_supplicant` and `hostapd` are now independent
  git repositories recorded as submodules, keeping the complete upstream hostap
  history to `hostap_2_12` with the FreeBSD port patches and this project's
  adaptation as commits on top.  The vendor snapshots, local patch files and
  hash manifests were removed; the vendor gates now verify the submodule pins,
  full history, component layout, adaptation and licence boundary.
- **POSIX OSAL.**  A first-party OS abstraction in `ports/posix/` replaces the
  former CMSIS-RTOS2/OSA surface.  It is used by LinuxKPI, the host binaries and
  the station port.
- **Station and AP ports.**  The station runs the standard upstream
  wpa_supplicant 2.12 process with the first-party driver and l2 backend in
  `ports/wpa_lkpi/`; `wifi-host` owns cfg80211/mac80211/rtw88, the TAP bridge
  and the private socket server (`host/sta_link_server.c` and
  `host/sta_link_events.c`).  The AP runs upstream hostapd 2.12 with
  `ports/hostap/` in `wifi-host-ap`.  Both roles use the TAP bridge in `host/`.
- **Build entry.**  `make` builds both host roles; the station role produces
  `wifi-host`, `wpa_supplicant` and `wpa_cli`.  `make check` runs the static
  gates, both builds and the host regressions.  Profiles are `host-sta`
  and `host-ap` with the host-only Kconfig options.
- **Station security feature set.**  The station keeps the port's existing
  internal-crypto WPA2-PSK/open feature set while gaining the standard
  config/ctrl_iface surface.  EAP/TLS, WPA3/SAE, WPS, P2P and D-Bus remain
  disabled and are documented as limits.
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

- The in-process station mode: `wifi-host` no longer links wpa_supplicant.
  Its `--connect`, `--open`, `--psk`, `--psk-file`, `--bssid` and
  `--join-timeout` options were removed; the standard `wpa_supplicant.conf`
  network block and `wpa_supplicant -i IFNAME -c CONF -D lkpi` replace them.
  `wifi-host --serve` plus the private station link serves the standard
  `wpa_supplicant` process.
- The custom `wifi-supplicant` CLI, private `wpa_runtime`/`eloop_lkpi` event
  loop and its event queue, the one-network `sta_wpa` bootstrap, and the old
  synchronous BSS-lookup/assoc-progress helper RPCs.  The station now uses
  upstream main/config/ctrl_iface/eloop and event-driven driver operations.
- The embedded-target build entry, image profiles, cases and tooling.
- The FreeRTOS and lwIP integration, the CMSIS-RTOS2 compatibility layer and
  its OSA/FreeRTOS glue.
- The Rockchip/BSP adaptation, the CherryUSB direct backend, the SDIO engine
  and the `rtl8189fs` SDIO line.
- The former NXP `wpa_supplicant-rtos` tree.

### Fixed

- LinuxKPI timers no longer create a POSIX `SIGEV_THREAD` helper per timer and
  a worker thread per expiry.  The OSAL now runs every timer from one managed
  deadline list, so an armed one-shot cannot silently lose its next callback
  when the process cannot create a thread; the mac80211 throughput trigger and
  the rtw88 LED blink timer both rely on that self-rearm.  `timer_delete_sync`
  now waits for an executing callback and releases the OSAL timer, with a
  surviving `timer_list` attached again by its next `mod_timer`; this also
  removes the per-A-MPDU-session timer leak that accumulated over long uptime.
  The LED trigger re-arms a still-requested blink when its timer is no longer
  pending, so a lost edge can no longer freeze the LED on.
- Association events now carry the selected operating frequency into
  wpa_supplicant.  The standard `wpa_cli status` therefore reports `freq=5200`
  (or the actual channel) instead of `freq=0`, and wpa_supplicant's internal
  `assoc_freq` is populated for channel-aware operations.
- Open-network association now sends the cfg80211 connect privacy flag only
  when an RSN/WPA IE or WPA protocol selection is present.  `WPA_KEY_MGMT_NONE`
  is a non-zero bitmask and an open network can still carry association IEs
  such as supported operating classes, so the previous test broke open-network
  join in the standard supplicant configuration.
- Station port: defer the optional pairwise `KEY_FLAG_NEXT` pre-install from
  upstream wpa_supplicant 2.12.  Installing it as a full pairwise key caused the
  AP to time out the 4-way handshake (reason 15); 2.4 GHz and 5 GHz association
  now completes and stays up.
- LinuxKPI skb geometry operations now accept a validated `frag_list` A-MSDU
  head.  CCMP TX on an aggregated frame pushes its header onto a non-linear
  skb; the pool previously refused that operation and the following `memmove`
  could fault.  Host A-MSDU aggregation now completes without that refusal.
