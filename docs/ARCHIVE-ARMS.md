# Historical build arms

Before 2026-12 this repository was configured by command-line settings.  Many
of them were one-off arms for a named investigation; they are not delivery
images and most are not kept as profiles.  This page is the record so the
history is not lost, and so a future investigation can rebuild the shape.

The authoritative mapping from an old setting to its current symbol is
`configs/LEVERS.tsv` (one row per setting: values, delivery default, target
symbol, legacy macro, disposition).  This page groups the ones whose
disposition is *archived*: selectable only by writing a defconfig and
rebuilding; the old command line is not a supported interface.

## Kept as diagnostic profiles

| Profile | Shape | Instruments |
|---|---|---|
| `rk3568-8822bu-diag-soak` | delivery throughput shape | fault-context witness + libusb URB transition ring |
| `rk3568-8822bu-diag-kill` | delivery throughput shape + late-enabled receive recovery | the forced-kill control |
| `rk3568-8822bu-diag-trace` | throughput shape with the historical 64-byte staging alignment | fault witness + URB transition ring |

These three are in `configs/` and in `configs/profiles.tsv` as
`tier=diagnostic`; they are not in the CI matrix but build like any other
profile.

## Archived settings (no profile)

| Old setting | Values | What it was for | Rebuild path |
|---|---|---|---|
| `AIR` | 0/1 | transmit/receive MCS and A-MPDU census | add `CONFIG_WIFI_DIAG=y` + `CONFIG_DIAG_AIR_CENSUS=y` to a copy of the throughput defconfig |
| `STAD` | 0/1 | cfg80211 station-view first scene | `CONFIG_DIAG_STAD=y` under the diagnostic gate |
| `TCPOBS` | 0/1 | TCP sender snapshot + 1 Hz RTT probe | `CONFIG_DIAG_TCP_OBSERVER=y` |
| `URBPROBE` | 0/1 | direct-backend URB transition ring | `CONFIG_DIAG_URB_PROBE=y` (direct backend only) |
| `STOPPROBE` | 0/1 | one Stop Endpoint probe per detected stall | `CONFIG_DIAG_STOP_PROBE=y` |
| `STALLSNAP` | 0/1 | receive-park first-scene snapshot | `CONFIG_DIAG_STALL_SNAPSHOT=y` |
| `SEAM` | 0/1 | seam-entry census + spin/C2H wraps | `CONFIG_DIAG_SEAM_CENSUS=y` |
| `TXAUDIT` | 0/1 | KPI queue-owner audit | `CONFIG_DIAG_TX_AUDIT=y` (recorded; the current KPI face does not link its hooks) |
| `USBOBS` | 0/1 | drain-stage observation | `CONFIG_DIAG_USB_OBSERVER=y` |
| `GEOCHK` | 0/1 | pool geometry pre-state wrap | `CONFIG_DIAG_GEO_CHECK=y` |
| `SKBQ` | 0/1 | skb queue owner / duplicate-enqueue audit | `CONFIG_DIAG_SKB_QUEUE_OWNER=y` |
| `SKBHOLD` | 0/1 | skb holder-identity table | `CONFIG_DIAG_SKB_HOLDER=y` |
| `STAB` | 0/1 | stability witness | `CONFIG_DIAG_STABILITY_WITNESS=y` (needs holder + geometry + freeze) |
| `FREEZE` | 0/1 | freeze witness + raw-priority sampler | `CONFIG_DIAG_FREEZE_PROBE=y` |
| `SCHEDOBS` | 0/1 | per-stall current-task histogram | `CONFIG_DIAG_SCHED_OBSERVER=y` (needs freeze probe) |
| `LADDER` | 0/1 | four-rate downlink ladder | `CONFIG_CASE_TPUT_RATE_LADDER=y` in a throughput defconfig |
| `PINGSOAK` / `PING_GAP_MS` | int | replace TCP phases with pings | `CONFIG_CASE_PING_SOAK` / `CONFIG_CASE_PING_GAP_MS` |
| `POOL=big` | - | larger skb pool geometry | `CONFIG_SKB_POOL_BIG=y` |
| `USBINFLIGHT=1` | - | single-transfer endpoint pipeline | `CONFIG_USB_EP_DEPTH_1=y` |
| `BA=0` | - | no TX aggregation kick | `CONFIG_STATION_BA=n` |
| `NETBUF=big` / `xl` | - | larger lwIP windows | `CONFIG_BSP_NETBUF_BIG=y` / `CONFIG_BSP_NETBUF_XL=y` |
| `BITE=1` | - | completion-context census | `CONFIG_BSP_USB_BITE=y` |
| `MON=1` | - | 2 s observer task | `CONFIG_CASE_OBSERVER_TASK=y` |
| `USBPOLL=0` | - | no lost-completion poll seam | `CONFIG_USB_COMPLETION_POLL=n` |
| `USBRECOVER=1` on libusb | - | always-on stuck-IN recovery (measured harmful on the libusb line) | `CONFIG_USB_RECEIVE_RECOVERY=y`; keep it off in delivery images |
| `USBRECOVER_LATE=1` | - | forced-kill control | `rk3568-8822bu-diag-kill` |
| `TDALIGN=64` | - | historical staging alignment (stall-dense trigger surface) | `CONFIG_STAGING_ALIGN_64=y`; `rk3568-8822bu-diag-trace` |
| `DRAINBAND=0..7` | int | completion-thread priority band | `CONFIG_USB_DRAIN_BAND` (1..7; delivery is 6) |
| `CPUOPP=boot` | - | keep the boot CPU operating point | `CONFIG_CPU_OPP_BOOT=y` |

## Why most of them are not profiles

A profile is a first-class, documented image: it is in the CI matrix or it is
one of the three named diagnostic shapes.  The arms above were each used for one
question and then stopped being useful; keeping thirty defconfigs would make the
profile list unreadable and the matrix unmaintainable.  The record above plus
`configs/LEVERS.tsv` keeps them reconstructible when a question comes back.
