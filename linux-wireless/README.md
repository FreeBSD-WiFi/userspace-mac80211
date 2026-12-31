# In-tree GPL wireless stack and driver

This directory carries the Linux cfg80211/mac80211 stack and the rtw88 USB
driver the host build compiles, so the build has no dependency on a Linux kernel
source tree.  The imported code strictly follows Linux mainline `v7.3-rc2`,
commit `df2908090cda368b01ff43709f51890076c56157`.  It is kept
upstream-identical except for `clang-format` formatting and the recorded
host-port delta below.  The files carry their original SPDX headers.

## Scope

| Path | Content | Files |
|---|---|---:|
| `net/wireless/` | cfg80211 source directory | 45 |
| `net/mac80211/` | mac80211 source directory | 96 |
| `drivers/net/wireless/realtek/rtw88/` | rtw88 driver directory (all chips in the upstream directory; the host build compiles the 8822B/8821C subset in `manifests/rtw88-*.sources`) | 98 |
| `lib/math/reciprocal_div.c`, `lib/crypto/aes.c`, `lib/crypto/fips-aes.h` | Linux library helpers linked by the GPL archive | 3 |
| `include/` | the Linux header closure the tracked sources actually include (list: `../manifests/linux-wireless-headers.txt`) | 76 |
| `COPYING` | GPL-2.0 licence text | 1 |

Only the source files listed in `manifests/linux-wireless.sources` and the two
chip manifests are compiled; the rest of the directory trees is retained for
upstream fidelity.  The 18 additional GPL headers that shadow the BSD LinuxKPI
face live separately in [`../linuxkpi-gpl/`](../linuxkpi-gpl/README.md).

## Host-port deltas

This is the only non-formatting local delta in the imported tree.  It was
explicitly approved for the host port on 2026-12-27 and is recorded in
[`../docs/PATCH-POLICY.md`](../docs/PATCH-POLICY.md).

| File | Symbol | Base import | Local value | Recorded reason |
|---|---|---|---|---|
| `drivers/net/wireless/realtek/rtw88/usb.h` | `RTW_USB_MAX_XMITBUF_SZ` | `(1024 * 20)` | `(1024 * 40)` | Host mac80211 A-MSDU frames are multi-kilobyte; a 40 KiB buffer lets the RTL8822B three-descriptor USB aggregator carry three maximum-size A-MSDUs per URB.  The per-chip `usb_tx_agg_desc_num = 3` limit is unchanged. |

The RTL8822B `usb_tx_agg_desc_num` is the hardware parser limit, not a tuning
ceiling: HalMAC accepts at most three descriptors per bulk transfer.  With the
500 us host TX hold feeding A-MSDUs to the driver and the buffer raised from
20 KiB to 32 KiB, the single-stream average rose from 1.22 to 2.36 frames per
USB TX transfer; the 128-stream counters then measured 2.39 at 32 KiB and 2.45
at 40 KiB.  On the host station's 5 GHz RTL8822BU path the maximum 15 s
aggregate upload observed was 234 Mbit/s receiver with 128 TCP streams,
`--ba-mode always`, the 500 us hold and three descriptors; the 32 KiB and
40 KiB builds both reached 234 Mbit/s.  The link-limited single-stream result
stayed around 53-56 Mbit/s and host CPU was not saturated, so the extra buffer
headroom improves USB batching rather than the AP/TCP-limited peak.  Raw bench
runs live outside the repository.

## Licence

The cfg80211/mac80211 sources are GPL-2.0.  The rtw88 files are
`GPL-2.0 OR BSD-3-Clause` per file; the host binaries link them against the GPL
cfg80211/mac80211 code, so the resulting binary carries GPL-2.0 obligations.
`COPYING` is the GPL-2.0 text.  This directory and `linuxkpi-gpl/` are the
tracked GPL locations in this repository; see the root `LICENSES.md`,
`docs/LICENSE-BOUNDARY.md` and `tools/check-license.sh`.

## Updating

1. Materialize the new Linux mainline pin (release tag and commit) in a
   scratch tree.
2. Copy the needed source directories, `lib/math/reciprocal_div.c`,
   `lib/crypto/aes.c`, the closure headers and `COPYING` here.
3. Re-evaluate the host-port deltas above against the new pin; reapply each
   kept delta with fresh bench evidence or remove it with owner approval.
4. Update the header list (`manifests/linux-wireless-headers.txt`), the source
   manifests and the provenance pin in this README in one commit.
5. Run `make check-static` and a host build.  No external tree is consulted by
   the build.

The frozen source manifest is `../manifests/linux-wireless.sources`; the
licence gate is `tools/check-license.sh` and the documentation index is
`../docs/`.
