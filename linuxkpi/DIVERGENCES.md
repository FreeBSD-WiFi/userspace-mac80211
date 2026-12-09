# linuxkpi — local divergences from the imported baseline

The import pin is `fdceccb9`; the bytes of every file are recorded in
`PROVENANCE.md`. This file is the complete list of edits made at import time.

| # | File | Change | Why |
|---|---|---|---|
| 1 | `include/net/cfg80211.h`, `include/net/mac80211.h`, `include/net/regulatory.h`, `include/linux/ieee80211.h`, `include/linux/nl80211.h` | **removed** | These are the prior line's BSD substitute faces for net80211. This project compiles the real GPL cfg80211/mac80211 and must take those names from `external/linux/include`; a substitute earlier on the include path would shadow them. |
| 2 | `include/linux/ip.h` | **removed** | Its custom `ip_hdr()` derived the IPv4 header from a net80211 frame geometry and pulled the substitute `linux/ieee80211.h`. The real GPL `linux/ip.h` is the one the stack compiles against. |
| 3 | `linuxkpi_netdev.c` | removed `#include <net/cfg80211.h>` and `lkpi_netdev_by_wiphy()` | The only consumer of that lookup was the net80211 cfg80211 substitute (`linuxkpi_cfg80211.c`), which is not imported. |
| 4 | `include/ulog.h` | **added** | The baseline used third-party uLog (MIT) for the severity enum; only the vocabulary is needed. The image's console sink is `ports/console.c`. |

## Not imported (and why)

| Path | Why |
|---|---|
| `linuxkpi_80211.c`, `linuxkpi_80211.h`, `linuxkpi_80211_helpers.c` | Substitute mac80211/ieee80211 face over net80211; this project uses the real mac80211. |
| `linuxkpi_cfg80211.c/.h`, `linuxkpi_txq.c/.h`, `linuxkpi_wiphy_work.c/.h` | net80211 bridge/txq/wiphy-work implementations. |
| `rtos/usb/lkpi_usb_cherryusb.c/.h` | USB backend bound to `usbh_urb`; this project's seam is libusb, and `ports/usb/lkpi_usb_libusb.c` provides that backend. |
| `rtos/usb/lkpi_usbh_class.*`, `lkpi_usbh_modeswitch.*` | Class hooks / ZeroCD switching; 8822BU has no ZeroCD and S4 binds interface 2 directly. |
| `lkpi_rxtrace.c`, `lkpi_census.c`, `lkpi_tcp_trace.c` | Diagnostics; the headers stay and compile to inline no-ops while the corresponding `CONFIG_LKPI_*` is off. |
| `pci/`, `sdio/`, `fw/` | No PCI/SDIO consumer and no vendored firmware blobs in this repo. |

## Boundary

The imported bytes are BSD-3 and stay in the **BSD compile group** (no
`external/linux/include` on its include path, so a GPL header cannot be
pulled in accidentally). Every API added later is recorded in
`PROVENANCE.md`'s consumer section or in `linuxkpi/PROVENANCE-ADDITIONS.md`.
