# Configuration

One image = one profile = one defconfig under `configs/`.  `Kconfig` is the
tree; a defconfig selects the values; the generator renders three files that
the build consumes.  Nothing else configures the image: a compile or link
command carrying a `-D` macro is rejected by `tools/check-no-d.sh`.

## The generated fragment

```sh
./make.rtos config PROFILE=rk3568-8822bu-tput
```

writes:

```
build/config/<profile>/generated/config.mk    make view (booleans normalized to 1/0)
build/config/<profile>/generated/config.h     C view (force-included everywhere)
build/config/<profile>/generated/manifest.json  inputs, outputs, every symbol value
build/config/<profile>/.config                kconfiglib file edited by menuconfig
```

- `config.mk` is included by the `Makefile`; `CONFIG_*` are the make variables.
- `config.h` is passed to every translation unit with `-include`.  It also
  carries the legacy macro names the existing sources use (`WIFI_*`,
  `LKPI_*`, `CONFIG_USBHOST_*`); the mapping and its value/presence semantics
  are in `tools/build/wifi_config.py`.
- `manifest.json` records the Kconfig/defconfig/generator hashes, the output
  hashes and every symbol value.  The profile name and the first 8 hex digits
  of `config.mk`'s hash are the image identity printed in the boot fingerprint.

The fragment is generated during make's read phase, so a cold tree builds
without a separate configuration step.

## Symbol groups

| Group | Symbols | Meaning |
|---|---|---|
| identity | `BSP_PROFILE` | BSP image profile name handed to the BSP build |
| radio | `WIFI_CHIP_8822B`/`WIFI_CHIP_8821C` (choice) | one chip per image: rtw88 source manifest, firmware blob and USB identity; 8821CU is libusb-only |
| platform | `BOARD_RK3568_ITX`, `CPU_OPP_BOOT`/`CPU_OPP_TOP` (choice), `CPU_HZ` (derived) | the only board; whether the image requests the top CPU operating point |
| backend | `BACKEND_LIBUSB`/`BACKEND_CHERRYUSB` (choice), `USB_COMPLETION_POLL`, `USB_RECEIVE_RECOVERY`, `USB_RECEIVE_RECOVERY_LATE`, `USB_EP_DEPTH_1`/`_2`/`_4` (choice; 4 is the EHCI shared-QH diagnostic), `USB_DRAIN_BAND` | which adapter is compiled and how deep/stubborn its transfer pipeline is |
| direct backend geometry | `CHERRYUSB_STAGE_SIZE`, `CHERRYUSB_STAGE_SLOTS`, `CHERRYUSB_TRANSFER_SLOTS` (depend on the direct backend) | staging block size and pool sizes of the direct adapter |
| transfer alignment | `STAGING_ALIGN_64`/`STAGING_ALIGN_32768` (choice) | receive staging block alignment; 32768 never crosses a controller chunk boundary |
| memory | `SKB_POOL_STD`/`SKB_POOL_BIG` (choice), derived pool sizes | fixed receive-path pool geometry |
| BSP handshake | `BSP_NETBUF_STD`/`_BIG`/`_XL` (choice), derived `LWIP_TCP_WND`/`LWIP_TCP_SND_BUF`, `BSP_USB_BITE` | lwIP window geometry and the completion-context census switch the BSP must build with |
| case | `CASE_PROBE`/`CASE_SCAN`/`CASE_FULLSCAN`/`CASE_JOIN`/`CASE_TPUT`/`CASE_AP`/`CASE_8189_SDIO`/`CASE_8189_STA`/`CASE_8189_STA_WPA2`/`CASE_8189_TPUT`/`CASE_8189_AP` (choice), `AP_FREQ_MHZ`, `AP_WPA2`, `AP_STOP_AFTER_A3`, `CASE_TPUT_SOAK`, `CASE_TPUT_RATE_LADDER`, `CASE_PING_SOAK`, `CASE_PING_GAP_MS`, `STATION_BA`, `CASE_OBSERVER_TASK`, `LWIPERF_CLIENT_DURATION_S` | which application is compiled and its shape; the 8189 AP symbols are described below |
| derived case wiring | `CASE_APP`, `CASE_USES_STA`, `CASE_USES_RADIO`, `CASE_USES_PSK`, `CASE_USES_NETIF`, `CASE_USES_FIRMWARE`, `CASE_8189` (hidden) | the case choice selects them; the Makefile reads only these, never a case name |
| diagnostics | `WIFI_DIAG` + `DIAG_*` | instruments; a delivery defconfig leaves the master switch off |

Every visible symbol has `help` text in `Kconfig`; `./make.rtos check-config`
enforces that, and that the generated header does not redefine a name from the
pinned wireless stack's fixed configuration (`manifests/config-mac80211.h`).

### RTL8821CU / EHCI profile rules

The 8821CU profiles (`rk3568-8821cu-probe`, `-scan`, `-fullscan`, `-join`,
`-ap`, `-ap-wpa2`) all select `CONFIG_USB_EP_DEPTH_1`.  The EHCI HCD gives each
in-flight URB its own QH while the endpoint has one shared data toggle, so a
second URB on the same endpoint loses packets; `lkpi_usb_libusb` also caps the
8821C bulk-IN length to 20 KiB, page-aligns it through bounce, and leaves the
8822B/xHCI path at 32 KiB.  See `docs/devices/rtl8821cu.md` §5 in the
repository root for the measured reason and evidence.  Do not copy these
settings into the 8822BU profiles: that card is on xHCI and uses depth 2.

### RTL8189FTV SDIO and AP profiles

The opt-in 8189 line has its own case choice values and app sources
(`apps/wifi-8189/`): `CASE_8189_SDIO`, `CASE_8189_STA`,
`CASE_8189_STA_WPA2`, `CASE_8189_TPUT` and `CASE_8189_AP`.  `CASE_8189_AP`
selects `CASE_8189` and `CASE_USES_NETIF`, selects `CASE_USES_PSK` when
`AP_WPA2=y`, and uses the hostapd AP MLME (`SUPP_NXP_HOSTAP_AP`) on top of
the vendor FullMAC AP path.  `AP_FREQ_MHZ` defaults to 2432 (ch5, HT20);
`AP_WPA2=n` is open and `AP_WPA2=y` is encrypted WPA2-PSK/CCMP.
`AP_STOP_AFTER_A3=y` is the bring-up arm (parks after the association/ping
gate); leaving it off runs the six-phase AP throughput profile.

The four AP profiles are diagnostic tier and leave `WIFI_DIAG=n`:
`rk3568-8189fs-ap` / `-ap-wpa2` (A1-A3) and `rk3568-8189fs-ap-tput` /
`-ap-wpa2-tput` (A4, six 30 s windows).  WPA2 AP profiles need the same
build-only passphrase input as station WPA2; open AP profiles do not.
The short-arm profiles exclude `ap_tput_8189.c`; the throughput profiles
compile `ap_8189.c` and `ap_tput_8189.c` and use the 8189 closure allow-list
for the hostapd AP seam.

### Dependencies

Relations that used to be hand-written error checks are Kconfig relations:

- `USB_RECEIVE_RECOVERY_LATE` depends on the libusb backend.
- The direct backend's geometry symbols depend on the direct backend.
- `DIAG_STABILITY_WITNESS` depends on the three instruments it reports into
  (`DIAG_SKB_HOLDER`, `DIAG_GEO_CHECK`, `DIAG_FREEZE_PROBE`).
- `DIAG_SCHED_OBSERVER` depends on `DIAG_FREEZE_PROBE`.
- The case choices `select` the shared translation units they need; a case
  cannot be built without its station bring-up, netif or firmware.

### The diagnostic gate

All instruments live under `WIFI_DIAG`.  A delivery defconfig leaves it off, so
an instrument cannot be enabled by forgetting to turn it off.  Only
diagnostic profiles can turn it on; they exist for named investigations and
are not in the CI matrix.  Diagnostic tier alone is not instrument-bearing:
the RTL8189FTV AP profiles are diagnostic but keep `WIFI_DIAG=n`.

## Editing a profile

```sh
./make.rtos menuconfig PROFILE=rk3568-8822bu-tput   # edit, then saves the defconfig
./make.rtos savedefconfig PROFILE=rk3568-8822bu-tput
./make.rtos check-config
```

`menuconfig` writes the kconfiglib `.config`, regenerates the fragment and
rewrites `configs/<profile>.defconfig` from it.  The defconfig is the durable
form: commit it, not `build/`.

## Adding a profile

1. Write `configs/<name>.defconfig`.  Start from the closest existing profile;
   the file is the only source of values.
2. Add a row to `configs/profiles.tsv` (`name`, tier, one-line purpose).
   `tier=first-class` puts it in the CI matrix; `tier=diagnostic` does not.
3. Run `./make.rtos profile-map` to regenerate `docs/PROFILE-MAP.md`.
4. Run `./make.rtos check-config`, then build the image.
5. If the profile is the new delivery shape, update the Status table's source
   record and the console-evidence excerpt with a real measurement; do not
   publish a number you have not measured.

## Adding a symbol

1. Add it to `Kconfig` with a prompt and `help`, in the right group, with
   `depends on`/`select` relations where the old build had hand-written checks.
2. If the existing C sources consume a legacy macro name, add the mapping to
   `tools/build/wifi_config.py` (value alias or presence alias - see the module
   docstring) and a row to `configs/LEVERS.tsv`.
3. Set it in the defconfigs that need it; run `./make.rtos check-config`,
   `./make.rtos check-no-d`, and build.

A **presence alias** is defined only when the feature is on, because the
consumer tests it with `#ifdef`/`#ifndef`; defining it to 0 would read as "on".
`tools/build/check-config-coverage.py` scans the consumers and fails when the
table and the sources disagree.

## BSP handshake

The BSP has its own profile system; this repository does not write it.  From
the profile's symbols the image builder passes exactly:

| BSP input | From |
|---|---|
| `LIBUSB` | the backend choice |
| `NETBUF` | the lwIP window choice |
| `BITE` | `BSP_USB_BITE` |
| `FREEZE` | `DIAG_FREEZE_PROBE` |
| `LWIPERF_CLIENT_SEC` | `LWIPERF_CLIENT_DURATION_S` |
| `FP_EXTRA` | `wifi=<profile>+<config-hash>` for the image fingerprint |

After the BSP build the handshake is verified (flag stamp values, library
symbols, `bsp-flags.mk`); a mismatch stops the build.  A stale BSP library from
another backend cannot be linked silently.

## The pinned stack's fixed configuration

`manifests/config-mac80211.h` is not a profile setting.  It describes the
feature set of the fetched wireless stack (station/AP, 8822B or 8821C USB, no
netlink/wext/mesh/PM); changing it changes what the pinned component commits
to, not a per-image choice.  It is copied to `build/gen/generated/autoconf.h`
for the stack's own `<generated/autoconf.h>` include, and the generator refuses
a name collision between the two configuration namespaces.

## Host tests are the one exception

The host tests under `tests/host/` compile with their own local `-D` values
(their recovery windows, ledger switches).  They are small host programs, not
images, and are not covered by the no-`-D` rule; `docs/TESTING.md` records the
exception and the reason.
