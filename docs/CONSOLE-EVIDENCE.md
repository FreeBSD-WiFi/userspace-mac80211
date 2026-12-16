# Console evidence

Selected console excerpts from the reference bench, one per stage.  They are
excerpts, not full logs: the complete transcripts stay with the project's
private records.  Edits are limited to removing repeated blank lines, internal
stage tags and lab addresses; the `PASS` lines and counters are verbatim.

The excerpts below predate the unified console sink and therefore show bare
`tag:` lines.  Current images prefix every post-boot line with a
boot-relative `[sec.mmm]` stamp, route KPI/hostap/BSP USB output through the
same sink, keep judged anchors at `ALWAYS`, and print iperf-style result
lines beside the machine anchors; see [`LOGGING.md`](LOGGING.md).

The images in these excerpts were built before the configuration refactor, so
their fingerprint line names the BSP profile and the source revision rather than
the `wifi=<profile>+<hash>` identity the current build adds.  A current boot's
fingerprint is shown at the end of the throughput section.

## Probe: the device is enumerated and attached

Image: libusb backend, probe case.  The case brings the controller up, the USB
class hook claims `0bda:b82c`, a minimal driver reads the descriptor through the
Linux `usb_control_msg` path and the attach succeeds.

```
 image: fingerprint profile=rk3568-itx-wifi-bsp sha=e461d7ea0dab compiler='aarch64-none-elf-gcc (xPack GNU AArch64 Embedded GCC x86_64) 13.2.1 20231009' freertos=V11.3.1 cherryusb=8de1d6a62735+a42b3966
 wifi-probe: ep=00000084
 wifi-probe: ep=00000005
 wifi-probe: ep=00000006
 wifi-probe: ep=00000087
 wifi-probe: ep=00000008
 wifi-probe: control rc=00000012
 wifi-probe: bcdUSB=00000210
 wifi-probe: idVendor=00000bda
 wifi-probe: idProduct=0000b82c
 usbkpi: 'wifi-probe' claimed 0bda:b82c
 wifi-probe: attach rc=00000000
 wifi-probe: PASS
```

## Join: firmware, scan, WPA2, netif, ping

Image: libusb backend, join case.  The pinned firmware is downloaded, the chip
initialised, `wlan0` registered, a scan finds the bench AP, the WPA2-PSK
4-way handshake completes, the mac80211 netdev is bridged to lwIP and the ping
arm answers 20 of 20.

```
 image: fingerprint profile=rk3568-itx-wifi-bsp sha=075b9f063e53 compiler='aarch64-none-elf-gcc (xPack GNU AArch64 Embedded GCC x86_64) 13.2.1 20231009' freertos=V11.3.1 lwip=77dcd25a7250+aa0fa162
 lkpi-usb: match
 lkpi-usb: alt=yes
 lkpi-usb: open
 lkpi-usb: claim
 lkpi-usb: probe
 lkpiu: Firmware version 30.20.0, H2C version 14
 lkpi netdev: registered wlan0
 usbkpi: 'rtw88' claimed 0bda:b82c
 lkpi-usb: probe rc=0
 wifi-join: mac=fc:22:1c:40:2e:a8
 wifi-join: crypto kat rc=00000000
 wifi-join: scan rc=00000000
 wifi-join: bss bssid=1c:a7:70:de:29:xx
 wifi-join: bss freq=00000980
 wlan0: authenticated
 wlan0: associated
 wifi-join: eapol msg1=1 msg3=1 state=3 mic_fail=0 key_fail=0 replay_drop=0
 wifi-join: netif up mac=fc:22:1c:40:2e:a8
 wifi-join: netif up ip=192.168.99.2 mask=255.255.255.0
 wifi-join: ping tx=20 rx=20 rtt_ms=1/2/10
 wifi-join: PASS
```

## Throughput: two 360 s windows

Image: `rk3568-8822bu-tput` (libusb backend, WPA2 station, two 360 s TCP windows;
downlink then uplink).  This excerpt is from the configuration-refactor round's
delivery build: the first line names the profile and the configuration hash, and
the phase reports are the acceptance numbers.  Rates are the receiving side's,
as the harness judges them.

```
 image: fingerprint profile=rk3568-itx-wifi-bsp sha=6bc97bcbe981 compiler='aarch64-none-elf-gcc (xPack GNU AArch64 Embedded GCC x86_64) 13.2.1 20231009' freertos=V11.3.1 wifi=rk3568-8822bu-tput+d0b20e68
 lkpiu: Firmware version 30.20.0, H2C version 14
 lkpi-usb: probe rc=0
 lkpi netdev: registered wlan0
 wlan0: associated
 wifi-tput: eapol msg1=1 msg3=1 state=3 mic_fail=0 key_fail=0 replay_drop=0
 wifi-tput: netif up ip=192.168.99.2 mask=255.255.255.0
 wifi-tput: ping tx=10 rx=10 rtt_ms=1/54/486
 wifi-tput: phase 1 report bytes=2030567448 ms=359959 kbit=45128 type=0
 wifi-tput: phase 2 report bytes=1383386524 ms=360001 kbit=30736 type=1
 wifi-tput: END ok=1 reason=phases
```

The fingerprint's `wifi=` token is the image identity: profile name plus the
first eight hex digits of the generated configuration's hash.  A boot whose
first line does not name the profile and hash you built is not evidence for
that image.
