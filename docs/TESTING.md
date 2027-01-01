# Testing

The gates answer different questions.  A result from one tier is not evidence
for another.

| Tier | Command | Answers | Needs |
|---|---|---|---|
| static | `make check-static` / `tools/ci.sh static` | do the licence boundary, documentation, vendor repositories and configuration agree with the tree? | python3 and git |
| host | `make check` / `tools/ci.sh host` | do both host roles build, and do the station-link, standard wpa_supplicant/wpa_cli, host AP runtime and OSAL timer regressions pass? | a C compiler, make, libusb-1.0 and python3 |
| full | `tools/ci.sh full` | is the firmware pin present and verified? | the host tier plus pre-fetched firmware |
| bench | the lab harness | did the radio scan, join, beacon and move bytes? | the hardware, an AP and peer, and lab credentials outside this repository |

Public CI runs `tools/ci.sh host`.  Board measurements are not part of any CI
tier and their raw evidence is kept outside this repository.

## Static gates

`tools/check-static.sh` runs:

- `tools/check-license.sh`: `external/` is not tracked; GPL is confined to
  `linux-wireless/` and `linuxkpi-gpl/`; the BSD `linuxkpi/` tree has no GPL
  file; the GPL trees carry their headers and licence text.
- `tools/check-doc-links.py`: every relative Markdown link resolves inside the
  repository.
- `tools/check-repo-shell.sh`: required release files exist, `VERSION` and
  `LICENSE` are well formed, and the documented scripts are executable.
- `tools/check-wpa-supplicant.sh` and `tools/check-hostapd.sh`: the two vendor
  supplicant repositories are at the submodule commits recorded here, retain
  the complete upstream hostap history and the component-only tree, carry the
  port and local adaptation commits, and keep the dual-licensed radiotap parser
  out of every build source list.
- `tools/build/check-public-language.py`: the public documents use descriptive
  vocabulary, not private run identifiers.
- `tools/build/kconfig-gen.py --validate`: `Kconfig` and both host defconfigs
  parse, render deterministically and do not collide with the fixed stack
  configuration.

## Host build and regression

`make check` runs the static gates, then `make -C host` (both roles), then
the four host regressions (`tests/host/hostap-runtime`,
`tests/host/sta-link`, `tests/host/wpa-standard` and
`tests/host/lkpi-timer`).

The station-link regression starts the real `host/sta_link_server.c` against a
stub cfg80211 seam in one process and the real supplicant-side
`ports/wpa_lkpi/sta_link_client.c` in another.  It drives INIT, modes, scan,
full scan-result enumeration, connect, connection state, key set/delete, EAPOL
receive and transmit, scan-done/association/disconnect event delivery, READY
and a second client after the first disconnects.  It needs no radio, no root
and no wpa_supplicant build.  The stub seam posts the same asynchronous event
messages the real host would.

The standard station regression (`tests/host/wpa-standard`) builds the real
`host/sta_link_server.c` and a fake cfg80211 seam that presents one open
network.  It starts the actual built `wpa_supplicant` binary with a standard
`wpa_supplicant.conf` and the `lkpi` driver, then uses the real `wpa_cli`
binary over the standard Unix ctrl_iface.  It checks config parsing,
`status`/`ping`/`list_networks`/`get_network`/`scan_results`, async scan-done
and association completion (including the reported operating frequency), local
disconnect and reconnect, a host-injected remote deauthentication (with the fake host paused so reconnect stays in
progress long enough to observe), reconnect after resuming the host, and
`save_config`.  This covers the external wpa_supplicant/wpa_cli interface
without radio hardware.  The security feature set in this test is an open
network; WPA2-PSK/EAPOL is covered by the station-link regression and by the
recorded 5 GHz bench below, not by this test.

The AP runtime regression links the real hostapd 2.12 runtime and driver
objects against a stub cfg80211 seam; it starts, enables and stops open and
WPA2 AP configurations without a radio.

The OSAL timer regression builds `ports/posix/lkpi_os.c` directly and covers a
one-shot expiry, 200 self-rearms from inside the callback, stop and restart,
delete while a callback is running, and repeated create/start/delete cycles.
These are the timer properties the mac80211 throughput LED trigger and its
blink timer depend on; it needs no radio or wireless core.

`wifi-host` and `wifi-host-ap` can also be exercised with `--init-only`, which
initialises LinuxKPI, runs the module-init walk, loads the driver shared
objects, registers the rtw88 USB drivers and checks that the in-process
nl80211 family exists.  A real-radio
scan or join needs the hardware and firmware; the split service's 5 GHz
WPA2-PSK bench is recorded below, while longer soak runs and other adapters or
APs remain open.  The host's cfg80211 callback wrappers (`cfg80211_scan_done`, `cfg80211_rx_assoc_resp`,
`cfg80211_auth_timeout`, `cfg80211_assoc_failure`,
`__cfg80211_disconnected`) are link-time hooks in the real host binary; the fake
host used by the standard station test injects the resulting event messages
directly rather than driving those cfg80211 callbacks.

## Firmware pin

`tools/ci.sh full` runs `tools/fetch-firmware.sh --check`, which verifies the
two pinned firmware blobs against the hashes recorded in
`manifests/firmware.sha256`.  The same check is available directly:

```sh
tools/fetch-firmware.sh --check
```

## Bench measurements

A bench result needs the command, the console, the firmware and image identity,
and the boot or run index.  Record the host binary build (profile and
configuration hash from its generated manifest), the adapter and firmware, the
peer AP or station, the host network setup and the exact traffic command.
Numbers from different CPUs, adapters, access points or days are not directly
comparable; say so when reporting them.

### Recorded split-station 5 GHz bench (2026-12-28)

Run index: `bench-5g-20261228-223902`.  The raw host, supplicant, iperf3, link
status and packet-capture logs are kept outside this repository on the bench
host.

- Host: FreeBSD 15.1-RELEASE-p5 amd64, Intel Xeon host.
- Build: `host-sta` profile; generated `config.h` SHA-256
  `1c0bd12e5ac58d545256cf74adb8dca3a52dc43ed0cdaf9ab880316969a41f57`.
  Station binary SHA-256:
  - `wifi-host` `d5f297eafc3459a2c0c5863979ffe4e998ebab461023ad667ee378561be7813e`
  - `wpa_supplicant` `7a03d67873c0a9c13e7da9a7c2107e120ae22351c327fb23980ee10ed78717f3`
  - `wpa_cli` `be4d175a1a14df0befb577ef1d2016caea4b93e85faa567a5ff667409ab0b25f`
- Adapter and firmware: RTL8822BU (`0bda:b82c`), `rtw8822b_fw.bin` (161240
  bytes), firmware 30.20.0, H2C 14.
- Peer: a 5 GHz WPA2-PSK AP, primary channel 5200 MHz, VHT 80 MHz, 2SS,
  BSSID-pinned; an iperf3 server on the same LAN (wired reference through
  `bge0`).  The AP SSID/passphrase are not stored in the repository.
- Service commands: `wifi-host --serve --tap uwifi0 --chip rtl8822bu
  --ba-mode always` with the default `--tx-agg-us 500`; standard
  `wpa_supplicant -i uwifi0 -D lkpi -c <wpa_supplicant.conf>` using a file
  network block pinned to the 5 GHz BSS; `wpa_cli` used the standard Unix
  ctrl_iface.  `wpa_cli status` reported `wpa_state=COMPLETED`, `freq=5200`.
- TAP setup: `192.168.133.62/32` on `uwifi0`, host route `192.168.133.40` via
  `uwifi0`; iperf3 was bound explicitly to the TAP source address.  The test
  used `iperf3 -B 192.168.133.62 -c 192.168.133.40 -t 60 -P 32 -i 1`, the
  equivalent `-P 16` run, and `-P 16 -R`.
- Stress results (60 s TCP, sender/receiver Mbit/s):

| Streams | Direction | Sender | Receiver | Sender retransmits |
|---:|---|---:|---:|---:|
| 32 | client -> server | 71.0 | 70.6 | 5882 |
| 16 | client -> server | 62.2 | 62.2 | 2844 |
| 16 | server -> client (`-R`) | 87.8 | 82.2 | 18 |

  The 32-stream reverse run failed during iperf3 reverse-stream setup after
  11 of 32 streams, with `unable to connect stream: Operation timed out`.
  Short 8- and 16-stream reverse probes succeeded (85.0 and 88.3 Mbit/s
  receiver, respectively).  The link remained `wpa_state=COMPLETED` at 5200 MHz
  after the runs, and the host's TAP shutdown report had 1025730 transmitted
  frames, no drops, no RX errors and no back-pressure retries.
- Same-run wired reference (`bge0`, 32 streams, 10 s): 97.2 Mbit/s receive for
  upload and 99.4 Mbit/s receive for download.  That path was therefore near
  100 Mbit/s at the time, so the Wi-Fi figures are not an isolated radio-rate
  measurement.  The older `maxup-baalways-p32-profile-iperf.log` result
  (176 Mbit/s) has no same-run wired baseline or recorded 5 GHz link state and
  is not directly comparable.
