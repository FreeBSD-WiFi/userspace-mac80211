# Userspace mac80211 host port

This directory builds the real `cfg80211` + `mac80211` + `rtw88` stack into a
normal host process.  Linux x86_64 is the reference target; FreeBSD amd64 is
the second target.  Unlike the Linux path in `userspace-wifi-hal`, where
mac80211 stays in the kernel, here the wireless protocol stack itself runs in
userspace.  The only hardware access is a libusb backend; the kernel wireless
subsystem is not used.

The FreeBSD target's design, implementation status and remaining gates are in
[`docs/FREEBSD-PORT.md`](../docs/FREEBSD-PORT.md).

The RTOS images and this port share the same imported `linux-wireless/`,
`linuxkpi/`, `linuxkpi-gpl/` and GPL driver source trees, plus the imported NXP
`wpa_supplicant-rtos` tree.  The host adds the OS/transport below them and two
ways to drive the stack:

- **scan mode** injects a scan through cfg80211's own nl80211 handler chain;
- **connect mode** starts the NXP wpa_supplicant STA task, joins a WPA2-PSK or
  open network, and exposes the in-process station as the host's TAP interface
  for DHCP, ARP and IP.

```text
Host network stack (Linux or FreeBSD; DHCP, ARP, IP, ping)
        |
    TAP uwifi0                         host/tap_netdev.c
        |  Ethernet frames
ports/netdev/lkpinetif.c               EAPOL sink + transmit hook
        |
cfg80211 + mac80211 + rtw88            GPL-2.0
        ^
        | cfg80211/nl80211 probe chain, keys, scan and association
ports/hostap_nl80211.c + ports/hostap/driver_lkpi.c + l2_packet_lkpi.c
        ^
        |
NXP wpa_supplicant-rtos STA            BSD-3-Clause
        |
LinuxKPI + USB URB engine (BSD-3-Clause) + POSIX CMSIS-RTOS2
        |
libusb backend + Linux usb_device view
        |
RTL8822BU / RTL8821CU USB radio
```

## Status

- 2026-12-19: on FreeBSD 15.1-RELEASE amd64, the same stack built, initialised
  the nl80211 family, loaded `rtw8822b_fw.bin`, handled the USB mode-switch
  retry, probed the RTL8822BU and completed a wildcard scan (25 BSS).  The
  FreeBSD TAP backend was exercised directly against the kernel: it created
  `uwifi0` with the requested MAC, brought it up, and removed the transient
  interface on close.
- Later the same day the FreeBSD host completed a WPA2-PSK join on 2.4 GHz
  (`PTK=CCMP GTK=CCMP`), brought `uwifi0` up, obtained a DHCP lease, passed
  ping 4/4 through the TAP, and carried TCP through the AP: an SSH banner plus
  a time-limited HTTPS download that moved several megabytes before the test
  timeout.
- A 2.4 GHz TCP throughput pass against an `iperf3` server on the same LAN,
  with the route forced through `uwifi0`, measured two 15 s runs in each
  direction: 6.84/8.22 Mbit/s client-to-AP and 15.0/15.2 Mbit/s AP-to-client
  at the receiver.  A reverse UDP run capped at 20 Mbit/s had 0 packet loss.
  The bridge shutdown line of the paired run was
  `TAP tx frames=41940 backpressure_retries=43 drops=0 rx_errors=0`.
- The connect path now passes `--freq` into the BSS lookup, so the dual-band
  AP can be pinned to one band.  With `--freq 5200` the host joined
  `44:df:65:e6:39:31` on 5 GHz; two 15 s runs in each direction measured
  30.3/30.4 Mbit/s client-to-AP and 47.6/47.1 Mbit/s AP-to-client at the
  receiver.  The bridge shutdown line was
  `TAP tx frames=141962 backpressure_retries=18 drops=0 rx_errors=0`.  Long
  stability runs are still open; see
  [`docs/FREEBSD-PORT.md`](../docs/FREEBSD-PORT.md).
- 2026-12-23: the host arms the best-effort TX block-ack session (TID 0) with
  a direction policy (`--ba-mode auto`, the default): it is armed after
  downlink traffic is observed and torn down when uplink dominates or the link
  goes idle.  Keeping BA on across uplink phases reproduces the board's
  `tx_stuck` shape, so `auto` leaves uplink without BA; `--ba-mode always`
  keeps the original always-on arm and `--ba-mode off` disables it.  On the
  bench 5 GHz BSS, a 30 s upload-first pair in auto mode measured 30.0/163
  Mbit/s and a 30 s download-first pair 162/30.6 Mbit/s; `always` measured
  51.5/150 Mbit/s in a 10 s pair.
- 2026-12-23: the host build now defaults to the
  `rk3568-8822bu-join-host` profile, the join shape with the 128/64/64 skb
  pool.  With the standard 48/32 pool, the TID-0 block-ack downlink recorded
  100-500 TAP backpressure retries at 107-113 Mbit/s; with the big pool the
  auto-policy downlink reaches 146-163 Mbit/s with `backpressure_retries=0`.
  A separate intermittent iperf3 control-plane stall was also seen once with
  BA off, so that residual issue is not fully explained by block-ack; see
  [`docs/FREEBSD-PORT.md`](../docs/FREEBSD-PORT.md).
- 2026-12-23: added a host-only `SIGUSR1` TXQ/station snapshot and caught a
  residual stall under `--ba-mode always`: after an upload, the reverse
  iperf3 client was stuck in TCP `SYN_SENT`; its SYN left `uwifi0` without a
  SYN-ACK, while ping to the gateway and server and a fresh `nc` to the
  server's port 5201 succeeded during the hang.  At the snapshot all station
  TXQs had zero depth, no queue was stopped, TID-0 TX BA was operational with
  no pending frames, the rtw88 TX worker was idle, and the STA stayed
  authorized.  That residual shape is not a mac80211 TXQ/BA stall; locating
  the lost/ignored SYN needs AP- or server-side captures.
- 2026-12-23: the snapshot now also reports the radio's TX-power and
  hardware-retry configuration.  The host has no `--txpower` or retry CLI
  options: mac80211 shows `power_level=20` dBm and retry `7/4` (user power
  unset, `max_data_retry=0`), but rtw88's `ops_config` does not consume either.
  TX power comes from the rtw88 efuse/worldwide regulatory table and the
  8822B hardware retry limit reads back as `REG_RETRY_LIMIT=0x2020`
  (short=32, long=32; the 6-bit fields allow up to 63).  Rate fallback counts
  are enabled (`REG_DARFRC=0x01000000`, `REG_DARFRCH=0x08070504`,
  `REG_RARFRCH=0x08070504`, `REG_BAR_MODE_CTRL+2=0x0801`), power save is off,
  and the regulatory state is worldwide (`alpha2=00`, efuse country
  `0xffff`) with SAR not limiting; at 5200/80 MHz the TX power indices are
  32-48 out of a maximum 63.
- 2026-12-24: the snapshot now includes the AP's HT/VHT A-MPDU capabilities
  and the rtw88 firmware RA report.  On the bench link the firmware reported
  VHT MCS9 2SS 80 MHz SGI (866.7 Mbit/s PHY), the AP advertised VHT max-A-MPDU
  exponent 7 and `max_rx_agg=64`, and TID-0 BA was operational, so the
  ~52 Mbit/s TCP upload is not a PHY-rate, TX-power, retry or BA-availability
  limit.  That upload recorded ~88 TCP retransmits/10 s with Cwnd collapsing
  to 1-90 KB; a BA-off run had no retransmits but only ~30 Mbit/s.  A 50
  Mbit/s UDP upload was lossless, while 300 Mbit/s offered UDP delivered
  ~93 Mbit/s (69% loss); four parallel TCP streams reached ~82 Mbit/s.  The
  Armbian RTL8822BU reference (265/132 Mbit/s) was measured on a Zyxel
  NWA130BE Wi-Fi 7 AP, so AP/air and host conditions differ.
- 2026-12-18: on Debian 12 x86_64 with an RTL8822BU (`0bda:b82c`), the host
  joined an existing WPA2-PSK access point through the imported NXP
  wpa_supplicant STA port.  The four-way handshake completed with
  `PTK=CCMP GTK=CCMP` (EAPOL tx/rx 2/2, PTK/GTK installed, no key errors),
  `uwifi0` appeared with the radio MAC, and the standard Linux stack ran DHCP
  over the TAP and pinged both the gateway and a public IPv4 address.  The run
  used an isolated network namespace so it did not disturb the host's existing
  Wi-Fi route.
- The scan path remains available in the same binary.  A wildcard scan
  returned 16 BSS in the final run (the count varies with the environment) and
  a directed scan returned the matching BSS.  On the initial cold start the
  first RTL8822BU probe went through the adapter's USB mode re-enumeration
  and the retry loop recovered it.
- The shared LinuxKPI skb layer now linearizes mac80211's TX A-MSDU
  `frag_list` before handing frames to rtw88.  On 5 GHz the host associated,
  obtained DHCP and carried bulk TCP without the former `geometry refused`
  skb-pool stall.  The static pool still logs transient `alloc refused`
  messages under sustained bursts.
- Both RTL8822BU and RTL8821CU driver source sets are built, and the CLI can
  select either.  RTL8821CU hardware was not available for this run.
- The in-process `wlan0` remains invisible to the kernel.  Linux sees the TAP
  interface, not a wireless netdev, and there is still no generic-netlink
  socket, `iw` integration or standard wpa_supplicant control interface.  The
  scan and connect commands run through the same nl80211/mac80211 paths the
  RTOS images use.

## Build

### Linux

Host prerequisites: `gcc`, `make`, `pkg-config`, the libusb development
headers (`libusb-1.0-0-dev` on Debian/Ubuntu), and for connect mode
`/dev/net/tun` plus `CAP_NET_ADMIN`.  No BSP, CherryUSB checkout or cross
compiler is needed.

```sh
tools/fetch-firmware.sh
make -C host -j"$(nproc)"
```

The build uses the `rk3568-8822bu-join-host` generated profile (the
`rk3568-8822bu-join` shape with the 128/64/64 skb pool; `CONFIG_WPA_STA=1`)
and both rtw88 chip source lists.  The image-builder
Makefile is deliberately untouched.  The imported NXP tree is compiled as its
own hostap world; its host shims are `host/include/fsl_os_abstraction.h`,
`host/include/lwip/`, `host/osa_posix.c` and `host/lwip_shim.c`.  The TAP
bridge is `host/tap_netdev.c`, with the Linux device setup in
`host/tap_linux.c`.

Output: `build/linux-host/wifi-host`.

### FreeBSD

Validated on FreeBSD 15.1-RELEASE amd64 with the base clang, GNU make and the
base libusb (`/usr/include/libusb.h`, linked with `-lusb`).  No package beyond
the base system is required.  The TAP driver (`if_tuntap`) must be in the
kernel; it is part of GENERIC.

```sh
gmake -C host -j"$(sysctl -n hw.ncpu)"
```

The Makefile selects the FreeBSD target from `uname -s`: it compiles
`host/tap_freebsd.c` instead of the Linux TAP setup, links librt for the POSIX
timer API, and writes the binary under `build/freebsd-host/`.

Output: `build/freebsd-host/wifi-host`.

## Run

### Linux run

The adapter's kernel driver must not own the Wi-Fi interface.  On the
development bench the kernel did not bind `rtw88_usb` to interface 2 of the
RTL8822BU, so no unbind was needed.  If it does bind on another host, unload or
unbind the kernel driver first, for example:

```sh
lsusb -t
sudo modprobe -r rtw88_usb rtw88_8822bu   # only if these modules are loaded
echo '<bus>-<port>:1.2' | sudo tee /sys/bus/usb/drivers/rtw88_usb/unbind
```

Use the device path reported under `/sys/bus/usb/drivers/rtw88_usb/` instead
of the placeholder above.  The adapter's Bluetooth interfaces (0 and 1 on the
RTL8822BU) can remain bound to `btusb`; this port only claims the Wi-Fi
interface (2).

The USB device node and, in connect mode, `/dev/net/tun` normally require root
or the corresponding capabilities.  Scan examples:

```sh
sudo ./build/linux-host/wifi-host --init-only
sudo ./build/linux-host/wifi-host --timeout 12
sudo ./build/linux-host/wifi-host --ssid '<ssid>' --freq 2437 --timeout 8
sudo ./build/linux-host/wifi-host --chip rtl8821cu
sudo ./build/linux-host/wifi-host --fw-dir /path/to/firmware --chip rtl8822bu
```

`--init-only` initialises LinuxKPI, runs the module-init walk, registers the
rtw88 USB drivers and checks that the nl80211 family exists, without touching
the hardware.  A scan prints one line per BSS to stdout:

```text
mac80211: 16 BSS
mac80211: BSS 24:cf:24:f7:e7:01 freq=2412 signal=-52.00 dBm beacon=100 privacy=1 ssid="X"
```

The signal is reported in cfg80211's mBm unit and converted to dBm for display.
`privacy=1` is the beacon's capability privacy bit.  `<hidden>` is a BSS whose
SSID element is empty.  Non-printable SSID bytes are replaced with `?` in the
display.  In scan mode `--freq` restricts the raw scan.  With `--connect` it
is a host-only scan hint that restricts the NXP supplicant scan to one
channel.  The STA driver glue passes both that channel and the configured
BSSID into the cfg80211 BSS lookup, so `--freq` and `--bssid` can pin the
target when an SSID is served by several BSSs.

### Connect, TAP, DHCP and ping

Put the WPA2 passphrase in a single-line file with restrictive permissions:

```sh
printf '%s\n' '<passphrase>' > /root/sta_psk
chmod 600 /root/sta_psk
```

Join a network and expose the station on a TAP interface named `uwifi0`:

```sh
sudo ./build/linux-host/wifi-host --chip rtl8822bu --connect \
    --ssid '<ssid>' --psk-file /root/sta_psk --tap uwifi0
```

`--open` joins an open network instead of using a passphrase.  `--bssid` pins
a particular BSS when the SSID is served by several access points, and
`--join-timeout` controls the association wait (default 60 seconds).  The
passphrase file is read during startup and the app never logs the passphrase;
prefer `--psk-file` over `--psk`, which puts the passphrase in the process
list.  The accepted passphrase length is 8-63 characters (the NXP glue takes a
passphrase, not a 64-hex raw PMK).  `--freq` pins the connect scan to one
channel; with a multi-BSS SSID, pair it with `--bssid` to select the exact
BSS.

`--ba-mode auto|always|off` controls the TID-0 TX block-ack policy.  `auto`
(the default) arms it only while downlink traffic dominates and tears it down
for uplink or idle, matching the board's phase rule; `always` arms it at
association, and `off` disables it.

In `--connect` mode, `SIGUSR1` asks the host for a one-shot diagnostic dump on
stderr:

```sh
sudo kill -USR1 "$(pgrep -x wifi-host)"
```

The snapshot prints the current vif/channel, station/AP link mode and
power-save state, RX/TX statistics, per-TID TXQ depth/backlog/flags, TID TX/RX
block-ack state, mac80211 queue stop reasons, rtw88 TX worker/TXQ-list state,
the AP HT/VHT A-MPDU capabilities and firmware RA report, the
regulatory/TX-power table and limits, the hardware retry/fallback registers,
and mac80211's configured power/retry values.  It is read-only and intended
for triage of TX/control stalls.

After association the program prints `host: READY tap=uwifi0`.  The TAP has the
same MAC address as the internal station, and Ethernet traffic now flows
between the TAP and the in-process mac80211 device.  The app does not configure
IP itself; use the host's normal DHCP client, NetworkManager, or `ip addr`.

When the host uplink already uses the same AP and subnet, an isolated network
namespace avoids route/NetworkManager interference.  This is how the connect
verification was run:

```sh
sudo ip netns add uwifi
sudo ip netns exec uwifi ip link set lo up
sudo ip netns exec uwifi ./build/linux-host/wifi-host \
    --chip rtl8822bu --connect --ssid '<ssid>' \
    --psk-file /root/sta_psk --tap uwifi0
```

In another terminal, configure the TAP and ping.  The helper
`host/udhcpc.sh` sets the IPv4 address and default route for BusyBox udhcpc
without touching `/etc/resolv.conf`:

```sh
sudo ip netns exec uwifi busybox udhcpc -i uwifi0 -n -q \
    -s ./host/udhcpc.sh
sudo ip netns exec uwifi ip -4 addr show uwifi0
sudo ip netns exec uwifi ip route
sudo ip netns exec uwifi ping -c 3 <gateway-address>
```

Outside a namespace, omit the `ip netns exec` prefix and let the distribution's
DHCP client or NetworkManager configure the TAP.  `--run-seconds N` exits after
N seconds of link uptime, which is convenient for scripted runs.  The TAP
disappears when the process exits.

### FreeBSD run

The adapter must not be claimed by a kernel driver.  On the tested FreeBSD
15.1 host the RTL8822BU appeared as an unclaimed `ugen` device and
`if_tuntap` was built in.  If an in-kernel USB wireless driver owns the
adapter, unload or detach it first; `usbconfig list` and `kldstat` show what
is bound.  The process needs access to the USB device and, in connect mode,
to the TAP control device.  Opening `/dev/tap` and configuring or renaming the
interface requires root unless the system is deliberately configured with
`net.link.tap.user_open`; TAP cloning also requires the default
`net.link.tap.devfs_cloning=1`.

The command line is the same as on Linux:

```sh
sudo ./build/freebsd-host/wifi-host --init-only
sudo ./build/freebsd-host/wifi-host --timeout 20
sudo ./build/freebsd-host/wifi-host --chip rtl8822bu --connect \
    --ssid '<ssid>' --psk-file /root/sta_psk --tap uwifi0
```

`--tap` creates or opens a FreeBSD `tap` clone, renames it to the requested
name, installs the radio's MAC address and brings it up.  The name must fit in
`IFNAMSIZ` (15 characters) and must not already exist.  The interface is
marked transient, so it disappears when the process exits.

After `host: READY tap=uwifi0`, configure the interface in the normal FreeBSD
network stack from another terminal:

```sh
ifconfig uwifi0
sudo dhclient uwifi0
ping -c 3 <gateway-address>
```

For a static address, use `ifconfig uwifi0 inet <address>/<prefix>` and
`route add default <gateway>` instead of `dhclient`.  A vnet jail is optional
and is not required for the first bring-up.  `--run-seconds` works as on
Linux; the TAP and its addresses disappear when the process exits.

## How it starts

1. `host_log_init()` installs a stderr sink for the LinuxKPI log formatter and
   `host_tick_start()` advances `jiffies` at 1 kHz from a POSIX timer.
2. `lkpi_core_init()` creates the system and BH workqueues (pthreads); the
   module-init section walk calls cfg80211/mac80211/rtw88 initialisation.
3. `lkpi_usb_init()` walks the `.lkpi_module` section and registers the two
   rtw88 USB drivers, then starts the URB drain thread.
4. The libusb backend opens the adapter, claims interface 2 and builds the
   minimal Linux `usb_device` / `usb_interface` objects.  The driver registry
   matches the driver's own ID table and runs its probe.  Firmware is loaded
   from disk and registered in the in-process firmware registry.
5. If the probe triggered the USB 3 persona switch, there is no `wlan0` yet;
   the target closes and reopens the controller and probes again.  Once
   `wlan0` exists, it is opened.
6. Scan mode triggers the scan through `lkpi_nl80211_trigger_scan()` and reads
   results from cfg80211's BSS database.
7. Connect mode binds `lkpinetif` to `wlan0`, then calls the NXP port's
   `lkpi_sta_start()`.  The imported `supp_main.c` creates its OSA task and
   adds one wpa_supplicant interface; NXP's `driver_lkpi.c` maps that
   interface's ops onto this port's cfg80211/nl80211 seam, and
   `l2_packet_lkpi.c` registers the EAPOL sink.  Once the four-way handshake
   completes (`WPA_COMPLETED`), the host creates the TAP.  A pthread reads
   frames from the TAP and hands them to `lkpinetif_tx_frame()`; mac80211
   receive frames go through `lkpinetif_deliver()` and are written to the TAP.

The imported LinuxKPI and stack are compiled with `-mgeneral-regs-only`: kernel
code is written assuming no FP/SIMD register state is live, and on x86_64 the compiler can
otherwise vectorise list initialisation into aligned SSE stores that fault on
naturally only 8-byte-aligned heap objects.  Keeping the kernel worlds
general-register-only mirrors the AArch64 images and avoids that class of
failure.  The NXP hostap world is compiled as normal hosted code and matches
the Cortex-A tree's unsigned `char` default.

The host links a small `--wrap=ieee80211_tx_dequeue` bracket
(`host/tx_dequeue_context.c`) so mac80211 sees the same transmit-dequeue
context the RTOS station images mark with `tx_health.c`.  The shared
`lkpi_netdev_xmit()` also records the Ethernet network-header offset in the
skb; the TAP path is the first host path that routinely carries generated
IPv6 frames, and mac80211's queue classifier reads the IPv4/IPv6 header through
that field.

## Expected messages and limits

- `failed to load regulatory.db` is expected: the in-process registry has the
  Wi-Fi firmware blobs but no regulatory database.  cfg80211 continues with
  the world regulatory domain.
- `write register ... failed` on the first RTL8822BU probe is how the USB mode
  switch shows up; the retry path is what makes `wlan0` appear.
- `lkpi: del_key ... rc=-67` lines during supplicant interface setup remove
  keys that do not exist yet; they are not association failures.
- The adapter can enumerate as `0bda:1a2b` (ZeroCD) for RTL8821CU; the libusb
  backend performs the eject and waits for `0bda:c820` before claiming it.
- Linux TAP creation requires `/dev/net/tun` and `CAP_NET_ADMIN`; the
  interface is not persistent and exiting the process removes it.  FreeBSD
  uses a transient `/dev/tap` clone and requires root or the corresponding
  devfs/TAP permissions; it also disappears on exit.
- Connect mode is one station and one network per run.  WPA2-PSK (CCMP) and
  open networks are what the NXP port here supports; there is no WPA3/SAE,
  EAP/802.1X or WPS.  There is no host AP mode.
- The NXP STA driver glue returns one matching BSS per scan.  Both the
  requested `--freq` and the configured `--bssid` are passed into the BSS
  lookup, so a dual-band/multi-BSS SSID can be pinned by channel and BSSID.
  Without a BSSID, several BSS on the same channel and SSID still resolve to
  the first matching entry.  The host-only scan-frequency hint above is not
  enabled in the RTOS images.
- A-MSDU subframes are linearized into a temporary heap-backed buffer and the
  subframe skbs are released.  When the shared skb pool is exhausted, the TAP
  reader keeps the current frame and retries it instead of dropping it, so
  the stack applies backpressure to the host network stack.  `alloc refused`
  messages can still appear while the frame is retried; they are allocation
  attempts, not lost frames.  On shutdown the bridge prints
  `host: TAP tx frames=... backpressure_retries=... drops=... rx_errors=...`.
  Internal consumers that cannot wait (for example the rtw88 USB TX
  aggregation buffer) fall back to smaller transfers.
- The hostap world is compiled without a control interface; traffic and state
  are observed through the host logs and the CLI.  There is no standard
  `iw`/`wpa_supplicant` control socket.
- The process owns the radio only while it is running.  Exit closes the libusb
  handle, stops the TAP bridge and ends the in-process driver.

## Provenance

The POSIX CMSIS-RTOS2 facade in `ports/posix/` and the libusb backend in
`host/usb_libusb.c` come from the sibling `userspace-wifi-hal` project's POSIX
port (BSD-3-Clause).  The POSIX facade was extended with the missing CMSIS calls,
zero-timeout semantics and a per-pthread identity fallback for threads that do
not enter through `osThreadNew()`.  The libusb backend is unchanged apart from the
owning build's include/type environment.  The `ulog.h` level vocabulary is the
one already used by the RTOS port.

The NXP `third-party/wpa_supplicant-rtos/` tree is used unchanged.  The host
shims in `host/include/`, `host/osa_posix.c`, `host/lwip_shim.c` and the NXP
port glue in `ports/hostap/` are BSD-3-Clause.  `host/tap_netdev.c` is the
shared TAP reader/backpressure bridge; `host/tap_linux.c`,
`host/tap_freebsd.c` and `host/tap_platform.h` are its platform halves.
`host/tx_dequeue_context.c` and `host/udhcpc.sh` are first-party host code.
The LinuxKPI, cfg80211, mac80211 and rtw88 trees are the same imported sources
used by the RTOS images in this repository.

Because the final process links GPL-2.0 mac80211/cfg80211 and rtw88, any
distributed binary of it carries those obligations even though the first-party
host and POSIX glue is BSD-3-Clause.
