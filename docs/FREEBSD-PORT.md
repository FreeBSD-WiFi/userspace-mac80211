# Userspace mac80211 on FreeBSD

The host port targets FreeBSD amd64 as its second platform.  It builds the same
userspace `cfg80211`/`mac80211`/`rtw88` stack as the Linux target, with a
FreeBSD TAP backend and the system libusb.  The process exposes the wireless
station or AP as a transient `/dev/tap` interface; the kernel wireless
subsystem is not used.  The station role is split across `wifi-host`, standard `wpa_supplicant` and
`wpa_cli`, connected by the same private Unix-socket station link and public
standard ctrl_iface as on Linux.

## Build

Use GNU make and the FreeBSD toolchain:

```sh
gmake -C host -j"$(sysctl -n hw.ncpu)"
gmake -C host station
gmake -C host ap
```

Prerequisites are a C compiler, `gmake`, `python3`, `pkg-config` and libusb.
The build uses the same `host-sta` and `host-ap` profiles as Linux.  Outputs are
`build/freebsd-host/wifi-host`, `build/freebsd-host/wpa_supplicant`,
`build/freebsd-host/wpa_cli` and `build/freebsd-host-ap/wifi-host-ap`; the
`if_tuntap` driver must be available.

## TAP backend

`host/tap_linux.c` opens `/dev/net/tun` with `IFF_TAP`; the FreeBSD backend in
`host/tap_freebsd.c` opens the clone device `/dev/tap`, renames the new
interface to the requested `--tap` name, installs the radio MAC and brings it
up.  The interface is marked transient and disappears when the process exits.
The shared reader/retry loop is in `host/tap_netdev.c`.

Opening `/dev/tap`, renaming the interface and configuring addresses require
root unless the host explicitly grants the relevant permissions.  The TAP name
must fit in `IFNAMSIZ` and must not already exist.

The command line is the same as on Linux:

```sh
sudo ./build/freebsd-host/wifi-host --init-only
sudo ./build/freebsd-host/wifi-host --timeout 20
sudo ./build/freebsd-host/wifi-host --chip rtl8822bu --serve --tap uwifi0
sudo ./build/freebsd-host/wpa_supplicant -i uwifi0 -D lkpi \
    -c /root/wpa_supplicant.conf
sudo ./build/freebsd-host/wpa_cli -i uwifi0 -p /var/run/wpa_supplicant status
```

After `host: READY tap=uwifi0`, configure the interface from the host network
stack:

```sh
ifconfig uwifi0
sudo dhclient uwifi0
ping -c 3 <gateway-address>
```

For a static address use `ifconfig uwifi0 inet <address>/<prefix>` and
`route add default <gateway>`.  The AP binary uses the same TAP path; run a DHCP
server or bridge on the AP's TAP.

## Verified path and open items

FreeBSD 15.1-RELEASE amd64 was used for the host port build.  The earlier
bring-up completed a probe and wildcard scan with an RTL8822BU, exercised the
TAP backend against the kernel, and completed a WPA2-PSK join with DHCP, ping
and short TCP transfers through a TAP.  Those join and throughput results were
measured with the previous in-process station port.  The current split station
(`wifi-host --serve` plus standard `wpa_supplicant`/`wpa_cli`) has host
regression coverage and a recorded 5 GHz WPA2-PSK bench run on the same
FreeBSD/RTL8822BU target; see [`TESTING.md`](TESTING.md) for the run identity,
results and the reverse-stream limitation.  The AP port (upstream hostapd 2.12)
has host regression coverage and build validation, but no real-radio pass yet.
Long stability runs and further adapter coverage are open.

## Limits

- The kernel sees the TAP interface, not `wlan0`.  There is no kernel wireless
  netdev, no generic-netlink socket for `iw`, and no hostapd control interface.
  The station does expose the standard wpa_supplicant Unix ctrl_iface.
- The station TAP interface is tied to the `wifi-host` lifetime; the host
  removes it when the wpa_supplicant connection closes (not on a link loss
  while the supplicant stays connected) and accepts a new supplicant.
- The three private station socket files are created mode 0600 and must be
  reachable by the same user; `wpa_supplicant` exits when the host event socket
  closes.
- The compiled station security set is WPA2-PSK/open with internal crypto;
  EAP/TLS, WPA3/SAE, WPS and P2P are not built.
- The firmware path and `--fw-dir` behaviour are shared with Linux.
