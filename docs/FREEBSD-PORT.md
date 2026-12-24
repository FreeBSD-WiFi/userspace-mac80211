# Userspace mac80211 on FreeBSD

Status: implemented and build-validated on FreeBSD 15.1-RELEASE amd64,
2026-12-19.  RTL8822BU probe and scan pass, and the FreeBSD TAP backend has
been exercised against the kernel.  A WPA2-PSK join completed, and DHCP,
ping, short TCP transfers and 2.4 GHz/5 GHz `iperf3` throughput passed through
the TAP.  Long stability runs and the other targets listed below remain open.
Reference implementation: the Linux x86_64 host target in this repository.

## Purpose and boundaries

The target is one FreeBSD userland process that runs the real Linux
`cfg80211` + `mac80211` stack and the `rtw88` driver on an RTL8822BU or
RTL8821CU USB radio.  The process owns the USB device through libusb and
presents the associated station as a FreeBSD TAP interface.  The normal
FreeBSD network stack supplies DHCP, ARP, IPv4, IPv6 and TCP.

The design keeps these boundaries:

- The Linux wireless stack is compiled into the process.  There is no kernel
  mac80211 module and no kernel LinuxKPI.
- FreeBSD's kernel `net80211` is not used for this target.  The TAP device is
  the only network integration point; the kernel only supplies TAP, USB
  access through libusb, threads, timers and the scheduler.
- The build uses the GPL sources tracked under `linux-wireless/` and the
  LinuxKPI layer tracked under `linuxkpi/` and `linuxkpi-gpl/`.  It does not
  read a Linux kernel source tree.  The input lists are the ones in
  [manifests/linux-wireless.sources](../manifests/linux-wireless.sources) and
  the rtw88 source manifests; the full reference for the imported sources is
  [linux-wireless/README.md](../linux-wireless/README.md).
- One process owns one radio and one station.  The current host supports
  WPA2-PSK and open networks only.  WPA3/SAE, EAP/802.1X, WPS and host AP mode
  are outside this port.
- Control is the command line described in
  [host/README.md](../host/README.md).  There is no generic-netlink control
  socket for `iw` or a standard `wpa_supplicant` control interface.

The Linux host target is the reference implementation for the same software
layers.  It uses Linux TUN/TAP for the network presentation; the stack above
that boundary is already intended to be platform independent.

## Implementation status

The FreeBSD target now builds from the same generated configuration and source
lists as the Linux target:

```sh
gmake -C host -j"$(sysctl -n hw.ncpu)"
```

The Makefile selects the target from `uname -s`, builds into
`build/freebsd-host/`, uses `host/tap_freebsd.c`, and links librt for the POSIX
timer API.  The host shared objects define `LKPI_USERSPACE=1`; the FreeBSD
kernel-only callout block in `linuxkpi/linuxkpi_core.c` is compiled only when
that marker is absent.  This keeps the FreeBSD userland process on its single
1 kHz host tick thread.

The TAP implementation is split into the shared reader/backpressure bridge
(`host/tap_netdev.c`) and two setup backends behind `host/tap_platform.h`:
`host/tap_linux.c` for `/dev/net/tun`, and `host/tap_freebsd.c` for FreeBSD.
The FreeBSD backend opens a `/dev/tap` clone, renames it to the requested
interface name, marks it transient, sets the radio MAC via `SIOCSIFLLADDR` and
brings it up.  Closing the control device destroys the interface.

Other porting changes are:

- executable discovery uses `sysctl(KERN_PROC_PATHNAME)` on FreeBSD, so the
  default firmware walk works from `build/freebsd-host/wifi-host`;
- the NXP task trampoline uses `pthread_set_name_np()` on FreeBSD;
- the libusb backend includes the base-system `<libusb.h>` on FreeBSD and the
  upstream `<libusb-1.0/libusb.h>` elsewhere;
- the signal implementation uses the LinuxKPI `lkpi_sighandler_t` type, which
  is the same type the signal header declares on every target;
- the supplicant scan glue passes the requested scan frequency and configured
  BSSID through `lkpi_sta_drv_bss_get()` / `lkpi_nl80211_bss_get()`, so the
  scan waits for and returns the matching BSS instead of a stale BSS from an
  earlier wildcard scan;
- the host KPI spinlocks are per-lock owner/depth locks.  The skb pool,
  workqueue/tasklet state, USB completion/sync state and RCU deferred list use
  dedicated locks, while RCU readers and BH depth use atomics.  The
  process-wide `osCriticalEnter()` section is no longer on the host data path.
- the host workqueue executor uses a small locked work ring and a wake
  semaphore posted only when the worker is idle; the RTOS builds keep the
  CMSIS message queue.

Validated on FreeBSD 15.1-RELEASE amd64 with the base clang and base libusb,
an RTL8822BU (`0bda:b82c`), and `external/firmware/rtw88`:

- `wifi-host --init-only` initialised LinuxKPI, ran the module-init walk,
  registered both rtw88 USB drivers and found the nl80211 family;
- the radio probe loaded `rtw8822b_fw.bin`, took the USB mode-switch retry
  path and registered `wlan0` with the radio MAC;
- a wildcard scan completed and printed 25 BSS on both bands;
- a standalone exercise of `host_tap_freebsd.c` created `uwifi0` with the
  requested MAC, brought it up, and removed it when the process closed;
- a WPA2-PSK connect to a 2.4 GHz AP completed the four-way handshake with
  `PTK=CCMP GTK=CCMP`, brought the TAP up, obtained a DHCP lease, passed ping
  4/4 through the TAP, and carried TCP through the AP: an SSH banner plus a
  time-limited HTTPS download that moved several megabytes before the test
  timeout.  The process printed
  `TAP tx frames=18 backpressure_retries=0 drops=0 rx_errors=0` on shutdown.
- two 15 s `iperf3` TCP runs in each direction against a same-LAN server,
  with the route forced through `uwifi0`, measured 6.84/8.22 Mbit/s
  client-to-AP and 15.0/15.2 Mbit/s AP-to-client at the receiver.  A reverse
  UDP run capped at 20 Mbit/s reported 0 packet loss.  The paired run's TAP
  counters were
  `tx frames=41940 backpressure_retries=43 drops=0 rx_errors=0`.
- on 5 GHz, with `--freq 5200` selecting `44:df:65:e6:39:31`, two 15 s
  `iperf3` runs in each direction measured 30.3/30.4 Mbit/s client-to-AP and
  47.6/47.1 Mbit/s AP-to-client at the receiver.  The TAP counters were
  `tx frames=141962 backpressure_retries=18 drops=0 rx_errors=0`.
- the host arms the best-effort TX block-ack session (TID 0) with a direction
  policy (`--ba-mode auto`, default): BA is armed after downlink traffic is
  observed and stopped when uplink dominates or the link goes idle.  Keeping
  BA on across uplink phases reproduces the board's `tx_stuck` shape, so
  `auto` runs uplink without BA; `--ba-mode always` keeps it armed from
  association, and `--ba-mode off` disables it.  With auto on the bench 5 GHz
  BSS, a 30 s upload-first pair measured 30.0/163 Mbit/s and a 30 s
  download-first pair 162/30.6 Mbit/s; `always` measured 51.5/150 Mbit/s in a
  10 s pair.  One of three repeated 10 s auto upload-first runs still stalled
  the iperf3 client (sender moved about 30.8 Mbit/s for 9.2 s, receiver
  reported 0, then the client hung until timeout) with BA off, so an
  intermittent iperf3/control-plane issue remains open independently of BA.
  A `SIGUSR1` TXQ/station snapshot added on 2026-12-23 caught a residual
  `--ba-mode always` stall in which the reverse iperf3 client sat in TCP
  `SYN_SENT` while ICMP to the gateway/server and a fresh `nc` to the server's
  port 5201 both succeeded.  All mac80211 TXQs had zero depth, no queue stop
  reason was set, TID-0 TX BA was operational with no pending frames, the
  rtw88 TX worker was idle, and the station remained authorized; that shape
  is not a TXQ/BA backlog.  The failed SYN/SYN-ACK needs AP- or server-side
  packet captures to narrow; the host-side snapshot is documented in
  [host/README.md](../host/README.md).
- the host currently has no TX-power or retry CLI knobs.  mac80211 reports
  `power_level=20` dBm and retry `7/4`, but rtw88's `ops_config` does not
  program either; the driver uses its efuse/worldwide regulatory TX-power
  table and the 8822B hardware retry limit reads back as
  `REG_RETRY_LIMIT=0x2020` (32 short, 32 long; fields allow up to 63).
  Rate fallback is enabled, power save is off, and the regulatory state is
  worldwide (`alpha2=00`, efuse country `0xffff`) with SAR not limiting.
  The SIGUSR1 snapshot reports these values for future stall triage.
- the snapshot also reads the AP's HT/VHT A-MPDU capabilities and the rtw88
  firmware RA report.  On the bench link the firmware reported VHT MCS9 2SS
  80 MHz SGI (866.7 Mbit/s PHY), the AP advertised VHT max-A-MPDU exponent 7
  and `max_rx_agg=64`, and TID-0 BA was operational, so the ~52 Mbit/s TCP
  upload is not a PHY-rate, TX-power, retry or BA-availability limit.  That
  upload recorded ~88 TCP retransmits/10 s; a BA-off run had none but only
  ~30 Mbit/s.  A 50 Mbit/s UDP upload was lossless while 300 Mbit/s offered
  UDP delivered ~93 Mbit/s (69% loss), and four parallel TCP streams reached
  ~82 Mbit/s.  Armbian's RTL8822BU reference (265/132 Mbit/s) was measured
  on a Zyxel NWA130BE Wi-Fi 7 AP, so AP/air and host conditions differ; the
  residual upload gap points at the AP receive side, air, or the host TX
  A-MPDU/USB path.
- the host defaults to the `rk3568-8822bu-join-host` profile, which is the
  join shape with the 128/64/64 skb pool.  The standard 48/32 pool recorded
  100-500 TAP backpressure retries at 107-113 Mbit/s AP-to-client; with the
  big pool the auto-policy downlink reaches 146-163 Mbit/s with
  `backpressure_retries=0`.

The AP used for these runs advertised the same SSID on several BSSIDs.  The
frequency- and BSSID-aware BSS lookup lets `--freq 5200 --bssid
44:df:65:e6:39:31` select the strong 5 GHz BSS; `--freq 2412` selects the
2.4 GHz BSS `24:cf:24:f7:e7:01`.  This is still one matching BSS per scan, not
a general multi-interface supplicant; see [host/README.md](../host/README.md).

RTL8821CU, FreeBSD/AArch64, vnet-jail isolation and long stability runs are
not validated on FreeBSD yet.

## Current reference solution

### Layers

```text
                    Linux network stack
                            |
                    TAP (Ethernet frames)
                            |
 +-------------------------- user process ----------------------------+
 | host/main.c: CLI, initialisation, radio lifecycle, scan/join       |
 | host/tap_netdev.c: TAP reader and receive bridge                   |
 | ports/netdev/lkpinetif.c: TAP <-> internal wlan0 handling          |
 | ports/hostap: NXP supplicant glue and driver operations            |
 | NXP wpa_supplicant-rtos: WPA2 station state machine                |
 | cfg80211 + mac80211 + rtw88 (linux-wireless/, GPL-2.0)             |
 | LinuxKPI core, USB core and kernel API layer (linuxkpi/, BSD-3)    |
 | host/osa_posix.c, host/lwip_shim.c, ports/posix: POSIX services    |
 | host/usb_libusb.c -> libusb -> RTL8822BU/RTL8821CU                |
 +--------------------------------------------------------------------+
```

The in-process `wlan0` is a synthetic Linux net device inside the process.
It is not registered with the host kernel.  The host's TAP interface is the
only net device the kernel network stack sees.

The main source pieces are:

| Area | Files | Role |
|---|---|---|
| Entry point and runtime | [host/main.c](../host/main.c), [host/host_platform.c](../host/host_platform.c) | Initialisation, scan and join commands, link lifetime, 1 kHz tick |
| TAP presentation | [host/tap_netdev.c](../host/tap_netdev.c), [host/tap_linux.c](../host/tap_linux.c), [host/tap_freebsd.c](../host/tap_freebsd.c) | Shared reader thread, receive delivery and transmit backpressure; per-OS TAP open/configuration |
| Device-to-network seam | [ports/netdev/lkpinetif.c](../ports/netdev/lkpinetif.c), [ports/netdev/lkpinetif_seam.h](../ports/netdev/lkpinetif_seam.h) | Ethernet framing, EAPOL split, transmit entry, interface binding |
| NXP station port | [ports/hostap](../ports/hostap), `third-party/wpa_supplicant-rtos/` | WPA supplicant integration, key setup, EAPOL, driver operations |
| Host services | [host/osa_posix.c](../host/osa_posix.c), [host/lwip_shim.c](../host/lwip_shim.c), [ports/posix/cmsis2.c](../ports/posix/cmsis2.c) | FreeRTOS/NXP OSA and CMSIS-RTOS2 on pthreads |
| USB transport | [host/usb_libusb.c](../host/usb_libusb.c) | libusb-backed USB controller/device model and URB transfers |
| Wireless stack | [linux-wireless/README.md](../linux-wireless/README.md), [linuxkpi/README.md](../linuxkpi/README.md) | cfg80211, mac80211, rtw88 and the Linux kernel API compatibility layer |
| Build | [host/Makefile](../host/Makefile), [Kconfig](../Kconfig), [manifests](../manifests) | Configuration, compile worlds, source lists, link |

### Runtime model

The process has these execution contexts:

- the main thread initialises the stack, handles scan or join, and waits for
  termination;
- a detached pthread advances LinuxKPI jiffies at 1 kHz;
- LinuxKPI workqueues and the in-process USB engine use pthreads;
- the NXP station port creates its own OSA task;
- the libusb backend uses the libusb event thread and its own transfer
  threads;
- the TAP reader thread moves Ethernet frames between the host network stack
  and the in-process net device.

The time source is the host platform's monotonic tick thread.  KPI timers,
workqueues, the USB transport and the NXP supplicant are all based on that
userspace time source.

### Data and control paths

- **Scan**: the CLI calls the cfg80211/nl80211 code directly, reads the BSS
  database and prints results.  There is no netlink socket between kernel and
  process.
- **Join**: `lkpi_sta_start()` creates the NXP station task.  The imported
  supplier code performs the four-way handshake, installs CCMP keys and
  reports `WPA_COMPLETED`.  The host then creates the TAP interface.
  `lkpinetif_tx_frame()` receives Ethernet frames from the TAP reader and
  passes them to mac80211.  `lkpinetif_deliver()` writes received Ethernet
  frames to the TAP.
- **Transmit**: TAP frame -> `lkpinetif_tx_frame()` ->
  `lkpi_netdev_xmit()` -> mac80211 -> rtw88 -> LinuxKPI USB core -> libusb.
  MAC80211 may build a TX A-MSDU with `frag_list`; the KPI skb layer
  linearizes it before rtw88, which does not accept a fragment list.  This
  path is required for 5 GHz operation.
- **Transmit backpressure**: `lkpinetif_tx_frame()` preserves `-ENOMEM` when
  no skb can be allocated.  The TAP reader retains the current frame and
  retries after yielding and a short wait instead of dropping it.  The
  counters are printed at shutdown.
- **Receive**: rtw88 receive URB -> mac80211 -> `lkpinetif_deliver()` -> TAP.
  The TAP write is non-blocking; a full TAP queue is counted rather than
  blocking the receive path.
- **EAPOL**: the supplicant's EAPOL frames use the same l2 packet path as
  802.1X control traffic and are not forwarded to the TAP data path.

### Build and link model

The host build is a direct GCC/clang compile of the imported sources, not a
kernel Kbuild:

1. `Kconfig` and the selected profile generate `config.h` and `config.mk` in
   the build directory.  The host target uses `rk3568-8822bu-join` by default.
2. The KPI world compiles the LinuxKPI files with the repository include
   paths and the generated configuration.
3. The GPL world compiles the source lists from
   [manifests/linux-wireless.sources](../manifests/linux-wireless.sources) and
   the rtw88 manifests, with the imported Linux-compatible headers.
4. The hostap world compiles the imported NXP supplicant and the host shims;
   the Linux TAP and Linux host code live in the host object list.
5. The final link uses a custom linker script,
   [host/linux-host.ld](../host/linux-host.ld), and
   `--wrap=ieee80211_tx_dequeue` for the transmit-context hook defined in
   [host/tx_dequeue_context.c](../host/tx_dequeue_context.c).

The KPI and GPL worlds are compiled with `-mgeneral-regs-only`; the comment
in [host/README.md](../host/README.md) records the reason.  The NXP/hostap
world is compiled as normal hosted code with `-funsigned-char`.  The host
uses the host libc and libusb headers; the Linux TAP bridge also takes Linux
UAPI headers from the host development environment.  No kernel build tree or
kernel internal headers directory is part of this model.

The baseline build commands on Linux are:

```sh
make -C host clean
make -C host -j"$(nproc)"
make -C tests/host/libusb-backend
```

### Current limits

These limits belong to the station implementation and are inherited by the
FreeBSD target:

- one station and one network per process;
- no host AP mode, WPA3/SAE, EAP/802.1X or WPS;
- the NXP STA glue exposes one matching BSS per scan; a multi-BSS SSID may
  require both `--freq` and `--bssid` to pin the target;
- the KPI skb pool is intentionally small, so bursty traffic can record
  allocation retries; the TAP reader retries those frames instead of
  dropping them.

## Portability review

### Components that can be reused

- The full GPL wireless stack and the LinuxKPI layer already build on LP64
  POSIX systems and have no dependency on a Linux kernel source tree.
- The POSIX CMSIS-RTOS2 facade already implements threads, mutexes,
  semaphores, timers and tick conversion on pthreads.  Its time and
  synchronization primitives are POSIX; the target release still needs a
  compile and runtime check.
- The libusb backend is already written around libusb 1.0 and contains
  FreeBSD-specific transfer handling.  Its header documents that FreeBSD
  base libusb's synchronous helpers cannot be used next to the backend's own
  event thread, and routes those transfers through the event-thread path.
- The host OSA and lwIP shims provide the NXP supplicant's OS services; most
  of their code is POSIX and can be reused.
- The KPI header typedefs and signal definitions already contain
  FreeBSD-specific guards; they should be kept rather than removed.

### Linux-specific pieces

The table below is the initial porting assessment.  The build, TAP, path,
thread-name, libusb header and POSIX timer items are now implemented as
described in "Implementation status" above; the userland/kernel guard and the
remaining risks are explained after the table.

| Area | Current Linux mechanism | FreeBSD action |
|---|---|---|
| Build tool | GNU make and Linux host flags in [host/Makefile](../host/Makefile) | Add a FreeBSD host target that can be driven by `gmake` and a supported compiler; keep the same generated configuration and source lists |
| TAP device | `/dev/net/tun`, `IFF_TAP`, `IFF_NO_PI`, `TUNSETIFF`, `SIOCSIFHWADDR` in [host/tap_netdev.c](../host/tap_netdev.c) | Create and open a FreeBSD `tap` clone, configure its MAC and up state with FreeBSD interfaces, and keep raw Ethernet framing.  There is no `TUNSETIFF` on FreeBSD |
| Linker | GNU-style [host/linux-host.ld](../host/linux-host.ld) and `-Wl,--wrap` | Validate the section-retention script and wrappers with the FreeBSD linker, or replace the script with an equivalent link rule |
| Compiler flags | `-mgeneral-regs-only`, `-fms-extensions`, `-fno-pie`, `-ffile-prefix-map` | Verify each flag with the FreeBSD compiler.  Keep the no-FP/no-SIMD intent for the kernel worlds; use the target compiler's supported form |
| libusb headers | `<libusb-1.0/libusb.h>` in [host/usb_libusb.c](../host/usb_libusb.c) | Use the target's libusb include layout (FreeBSD base libusb is normally `<libusb.h>`), or provide an include bridge.  Keep the existing FreeBSD transfer code |
| Firmware discovery | `readlink("/proc/self/exe")` in [host/main.c](../host/main.c) | Use a FreeBSD executable-path mechanism or require `--fw-dir`; preserve the directory walk and the explicit override |
| OSA thread names | `pthread_setname_np()` in [host/osa_posix.c](../host/osa_posix.c) | Use FreeBSD's `pthread_set_name_np()` through a small portability wrapper |
| NXP random service | `<sys/random.h>` and `getrandom()` in [host/osa_posix.c](../host/osa_posix.c) | Use the target's supported random API; retain a safe fallback for older releases |
| Network setup | Linux network namespaces, `ip`, and `busybox udhcpc` in the host procedure | Configure the FreeBSD TAP with `ifconfig` and a FreeBSD DHCP client or static IPv4/IPv6.  A vnet jail is an optional isolation mechanism, not required for bring-up |
| Net-device isolation | Linux network namespace in test scripts | Run in the host network stack first.  If a vnet jail is required later, both the TAP device and USB device access must be made available inside the jail |
| Time base | Linux host tick thread; FreeBSD kernel callout code in [linuxkpi/linuxkpi_core.c](../linuxkpi/linuxkpi_core.c) | For a FreeBSD user process, keep the host tick thread and prevent the kernel callout path from being compiled.  See below. |

### Kernel versus userland on FreeBSD

The current shared source already has `__FreeBSD__` conditionals, but they do
not all describe the same environment:

- The `__FreeBSD__` branches in [host/usb_libusb.c](../host/usb_libusb.c)
  belong to the userland libusb backend.  They must remain active.
- The `__FreeBSD__` block in [linuxkpi/linuxkpi_core.c](../linuxkpi/linuxkpi_core.c)
  includes `<sys/kernel.h>` and uses the kernel `callout` API to advance
  LinuxKPI jiffies.  That code belongs to a FreeBSD kernel context.  A
  FreeBSD userland compile also defines `__FreeBSD__`, so it would try to
  compile kernel-only code and would also compete with the host tick thread.
- The `__FreeBSD__` guards in headers such as
  [linuxkpi/include/linux/types.h](../linuxkpi/include/linux/types.h) and
  [linuxkpi/include/linux/signal.h](../linuxkpi/include/linux/signal.h)
  prevent duplicate kernel/libc type definitions.  They are useful for a
  userland build and should be reviewed individually rather than disabled
  globally.
- Do not compile away `__FreeBSD__` globally: the system headers and the
  libusb backend need the compiler's FreeBSD target macros.

The port should add an explicit userland build marker and use it to gate the
kernel-only FreeBSD paths.  The host tick thread in
[host/host_platform.c](../host/host_platform.c) must remain the only source
of `lkpi_tick_advance()` in the FreeBSD userland process.  The remaining
LinuxKPI/KPI interface assumptions (errno values, type widths, alignment and
page handling) should be checked with the chosen compiler and target release.

The sibling `userspace-wifi-hal` FreeBSD path keeps its network stack in the
kernel; it is not the target here.  Its libusb/POSIX work is still relevant,
and the corresponding FreeBSD handling is already present in this
repository's libusb backend.

## FreeBSD target design

### Process shape

The FreeBSD binary keeps the same layers and the same source ownership.  Its
only new OS boundary is:

```text
FreeBSD network stack  <->  TAP  <->  host/tap_netdev.c
                                            |
                                   lkpinetif + mac80211 + rtw88
                                            |
                                  LinuxKPI (userland) + POSIX
                                            |
                              libusb -> USB device
```

The in-tree LinuxKPI is the compatibility layer.  The FreeBSD kernel's
LinuxKPI support is not part of this target.  The kernel provides only the
TAP device, libusb access, threads, timers and scheduling.

### Build target

Add a FreeBSD host target rather than changing the RTOS image profile.  The
target should:

1. Use the same `Kconfig` profile and generated configuration.  The current
   host profile requires a station-capable profile (`CONFIG_WPA_STA=1`).
2. Compile the same KPI, GPL, hostap and host source sets, with an
   OS-specific host object list.
3. Use the target's compiler and libusb.  If the target's libusb has no
   pkg-config metadata, pass its include and link flags explicitly.
4. Drop the Linux-only libudev rpath rule and verify the link flags.
5. Verify the custom linker script and the `--wrap` hook on the target
   linker.  If the script is not accepted, provide an equivalent retention
   rule for the `.lkpi_init`/`.lkpi_module` sections and the
   `ieee80211_tx_dequeue` wrapper.
6. Add a target-specific build directory and keep the Linux build available
   for comparison.

Record the chosen FreeBSD release and architecture in the build file.  The
current host target is x86_64.  A FreeBSD/amd64 target is the shortest
bring-up path because it matches the current compiler and test environment;
a FreeBSD/AArch64 target is needed for the RK3568 class of hardware and must
be built with a matching sysroot and compiler.  The wireless and LinuxKPI
sources are LP64 and contain no x86-specific logic outside the build flags.

### TAP backend

Keep the common reader, frame-retry and receive-delivery logic in the host
code.  Replace only the platform setup and I/O glue with a FreeBSD TAP
implementation:

- create or open a FreeBSD TAP device and keep the actual interface name
  returned to the CLI;
- install the station's MAC address and bring the interface up through
  FreeBSD's interface configuration path;
- read and write raw Ethernet frames.  Validate the frame boundary behavior
  of the chosen FreeBSD release; there is no Linux `IFF_NO_PI` flag in this
  path;
- use `poll()` and non-blocking I/O as the Linux reference does;
- preserve the `lkpinetif_tx_frame()` `-ENOMEM` retry loop, the RX write
  counter and the shutdown statistics line.

The operating-system split should leave one implementation of the reader and
backpressure loop, for example a common `tap_netdev.c` plus a Linux setup
file and a FreeBSD setup file.  Do not duplicate the retry/backpressure logic
between the two systems.

### Runtime setup

1. Ensure no in-kernel wireless driver owns the RTL8822BU/RTL8821CU
   interface.  The userland driver claims the USB interface; a kernel driver
   holding it prevents that.
2. Start the process with access to the USB device and to `/dev/tapN` (or
   the relevant FreeBSD device nodes).  Use devfs rules or the appropriate
   privileged account for access.
3. Bring up the TAP interface, assign the address and route, and start the
   station join.
4. Fetch the rtw88 firmware into the expected directory or pass `--fw-dir`.
   The firmware is not part of the tracked source tree.

The Linux test instructions use network namespaces and `busybox udhcpc`.
Those commands do not have a one-to-one replacement.  The first FreeBSD
target should run in the host network stack, use `ifconfig` plus a FreeBSD
DHCP client or a static address, and verify ping and TCP.  Network isolation
can later be provided by a vnet jail if the device-access rules are
straightforward; it is not required to bring up the data path.

### Firmware and USB

The default firmware directory walk is convenient on Linux because
`/proc/self/exe` provides the process path.  On FreeBSD, either implement a
path lookup through the supported process information interface or make
`--fw-dir` the documented method.  Keep the walk from the executable
directory to a repository root if the binary is still built in-tree.

The libusb backend should be reused rather than rewritten.  Its FreeBSD
transfer branches, event-thread control-transfer path, async URB completion
and cancellation handling are already present.  Validate them on the chosen
release with the actual adapter:

- interface claim and release;
- control transfers during firmware download and USB mode switching;
- 32 KiB bulk receive transfers and the USB 3 mode switch;
- URB cancellation during shutdown.

### Licensing

The final binary links GPL-2.0 `cfg80211`/`mac80211` and rtw88 code.  The
existing licence notes in [LICENSES.md](../LICENSES.md) apply unchanged to a
FreeBSD build; do not strip SPDX headers or move GPL code out of its tracked
locations.

## Implementation checkpoints

| Checkpoint | Work | Exit condition | State |
|---|---|---|---|
| Build skeleton | Add the FreeBSD host target, compiler/link flags, libusb selection and the userland/kernel KPI guard | The binary links and `--init-only` reports the nl80211 family and initialised stack | **Pass** on FreeBSD 15.1 amd64 |
| Device probe | Verify libusb permissions, firmware loading and the USB mode switch against an RTL8822BU/RTL8821CU | The radio appears as the in-process `wlan0` and the interface can be opened | **Pass** for RTL8822BU; RTL8821CU open |
| Scan | Exercise the direct cfg80211/nl80211 scan path | A BSS list is printed | **Pass** (25 BSS) |
| Join and TAP | Run the NXP WPA2-PSK flow, configure the FreeBSD TAP, DHCP and ping | Join completes, TAP traffic passes, and the process prints its shutdown counters | **Pass** (PTK/GTK CCMP, DHCP, ping 4/4) |
| Data path | Exercise TCP with the existing A-MSDU linearization and TAP retry path | Uplink and downlink TCP complete without skb geometry refusals | **Pass** (2.4/5 GHz `iperf3`, 2x15 s each direction; no skb geometry refusals in the log) |
| Stability | Re-run the Linux host's long bidirectional TCP procedure and the host and backend regression checks on FreeBSD | Throughput stays nonzero over the run and the host tests and static checks pass | Short runs **pass**; long soak **open** |
| Shared-tree regression | Run the RTOS static and representative image gates if shared files changed | Existing image profiles remain buildable | Host USB-backend test and doc/no-D/license gates pass; image gates not run on FreeBSD |

The join/data-path run printed the userland shutdown line
`host: TAP tx frames=... backpressure_retries=... drops=... rx_errors=...`
from [host/tap_netdev.c](../host/tap_netdev.c) so that the platform's
allocation behavior and queue behavior are visible in the test log.  A long
stability run still needs the same line after sustained bidirectional TCP.

## Risks and open decisions

- **FreeBSD userland versus kernel selection:** resolved with the explicit
  `LKPI_USERSPACE` host marker; the kernel `callout` path and `<sys/kernel.h>`
  are compiled only when it is absent.
- **Linker and compiler flags:** the GNU linker script, `--wrap`,
  `-mgeneral-regs-only` and `-fno-pie` were accepted by FreeBSD/clang 19 and
  lld on amd64.  The AArch64 target has not been built.
- **TAP behavior:** opening `/dev/tap`, renaming, setting the MAC, bringing the
  interface up and transient destruction were validated on FreeBSD 15.1.  The
  full mac80211 data path then passed a WPA2 join, DHCP, ping, short TCP and
  2.4 GHz/5 GHz bidirectional `iperf3` runs.
- **libusb transport:** FreeBSD's libusb has different synchronous-helper
  behavior; the existing backend already avoids the problematic calls, but
  the probe, firmware download, mode switch and scan have now been exercised.
  Short TCP and 15 s `iperf3` transfers over the TAP also passed; a long soak
  and the shutdown URB cancellation path have not been measured.
- **Supplicant services:** check pthread cancellation, thread naming,
  random-number access and POSIX timer behavior in the NXP OSA shims.  These
  compile and run on FreeBSD, and the WPA2 4-way handshake completed.  Long
  runs that exercise task cancellation have not been done.
- **Device ownership and isolation:** decide how to give a user process (or
  a vnet jail) access to the USB device and TAP node without leaving an
  in-kernel wireless driver attached.  The tested adapter was an unclaimed
  `ugen` device, so no detach was needed; vnet-jail access is still open.
- **Existing station limits:** the single-BSS scan behavior and the small
  KPI skb pool are independent of FreeBSD.  They should not be mixed with
  porting failures; check the same failure signatures on both systems.
- **Target release and architecture:** FreeBSD 15.1-RELEASE amd64 is the
  validated target.  FreeBSD/AArch64 still needs a matching sysroot and
  compiler test.

## Related documents

- [host/README.md](../host/README.md) — Linux and FreeBSD host operation,
  dependencies and limits.
- [docs/ARCHITECTURE.md](ARCHITECTURE.md) — repository layers and the libusb
  backend contract for the RTOS images.
- [linux-wireless/README.md](../linux-wireless/README.md) and
  [linuxkpi/README.md](../linuxkpi/README.md) — provenance and build
  independence from a kernel source tree.
- [docs/TESTING.md](TESTING.md) — existing host tests and repository gates.
