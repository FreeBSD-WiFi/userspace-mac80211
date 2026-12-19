# Linux userspace mac80211 port

This directory builds the real `cfg80211` + `mac80211` + `rtw88` stack into a
normal Linux x86_64 process.  Unlike the Linux path in
`userspace-wifi-hal`, where mac80211 stays in the kernel, here the wireless
protocol stack itself runs in userspace.  The only hardware access is a
libusb backend; the kernel wireless subsystem is not used.

The RTOS images and this port share the same imported `linux-wireless/`,
`linuxkpi/`, `linuxkpi-gpl/` and GPL driver source trees, plus the imported NXP
`wpa_supplicant-rtos` tree.  The host adds the OS/transport below them and two
ways to drive the stack:

- **scan mode** injects a scan through cfg80211's own nl80211 handler chain;
- **connect mode** starts the NXP wpa_supplicant STA task, joins a WPA2-PSK or
  open network, and exposes the in-process station as a Linux TAP interface for
  DHCP, ARP and IP.

```text
Linux network stack (DHCP, ARP, IP, ping)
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

Host prerequisites: `gcc`, `make`, `pkg-config`, the libusb development
headers (`libusb-1.0-0-dev` on Debian/Ubuntu), and for connect mode
`/dev/net/tun` plus `CAP_NET_ADMIN`.  No BSP, CherryUSB checkout or cross
compiler is needed.

```sh
tools/fetch-firmware.sh
make -C host -j"$(nproc)"
```

The build uses the `rk3568-8822bu-join` generated profile
(`CONFIG_WPA_STA=1`) and both rtw88 chip source lists.  The image-builder
Makefile is deliberately untouched.  The imported NXP tree is compiled as its
own hostap world; its host shims are `host/include/fsl_os_abstraction.h`,
`host/include/lwip/`, `host/osa_posix.c` and `host/lwip_shim.c`.  The TAP
bridge is `host/tap_netdev.c`.

Output: `build/linux-host/wifi-host`.

## Run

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
channel; pair it with `--bssid` when the SSID is served by several BSSs,
because the current STA driver glue exposes only one matching BSS to
wpa_supplicant.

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

`--open` joins an open network instead of using a passphrase.  `--bssid` can
pin a particular BSS when the SSID is served by several access points, and
`--join-timeout` controls the association wait (default 60 seconds).  The
passphrase file is read during startup and the app never logs the passphrase;
prefer `--psk-file` over `--psk`, which puts the passphrase in the process
list.  The accepted passphrase length is 8-63 characters (the NXP glue takes a
passphrase, not a 64-hex raw PMK).  `--freq` pins the connect scan to one
channel, which is usually needed together with `--bssid` on a multi-BSS SSID.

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
- TAP creation requires `/dev/net/tun` and `CAP_NET_ADMIN`.  The interface is
  not persistent; exiting the process removes it.
- Connect mode is one station and one network per run.  WPA2-PSK (CCMP) and
  open networks are what the NXP port here supports; there is no WPA3/SAE,
  EAP/802.1X or WPS.  There is no host AP mode.
- The NXP STA driver glue currently returns one matching BSS per scan.  On an
  SSID with several BSSs (such as a dual-band AP), a `--bssid` pin can
  therefore miss its target unless `--freq` restricts the scan to that BSS's
  channel.  The host-only scan hint above is not enabled in the RTOS images.
- A-MSDU subframes are linearized into a temporary heap-backed buffer and the
  subframe skbs are released.  When the shared skb pool is exhausted, the TAP
  reader keeps the current frame and retries it instead of dropping it, so
  the stack applies backpressure to the Linux network stack.  `alloc refused`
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
port glue in `ports/hostap/` are BSD-3-Clause.  `host/tap_netdev.c`,
`host/tx_dequeue_context.c` and `host/udhcpc.sh` are first-party host code.
The LinuxKPI, cfg80211, mac80211 and rtw88 trees are the same imported sources
used by the RTOS images in this repository.

Because the final process links GPL-2.0 mac80211/cfg80211 and rtw88, any
distributed binary of it carries those obligations even though the first-party
host and POSIX glue is BSD-3-Clause.
