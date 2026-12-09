#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Re-import the first-party BSD-3 linuxkpi baseline from the sibling
# freewificam repository at its recorded pin (ADR-0003, S4.0).
#
#   tools/import-linuxkpi.sh [--from DIR] [--check]
#
# The import is a one-time vendoring: the bytes are committed here and the
# script records the source commit and per-file sha256 so the baseline can be
# re-derived and audited. It does NOT import the net80211/mac80211 substitute
# faces or the net80211 bridge: this project runs the real mac80211, so those
# would shadow the GPL headers the stack needs (see docs/GPL-SOURCES.md §4).
#
# What is imported
#   components/linuxkpi/rtos/{linuxkpi_core.h,linuxkpi_impl.h,*.c}
#   components/linuxkpi/rtos/{include,skbuff,usb/{linuxkpi_usb.*,lkpi_usb_backend.h}}
#   components/linuxkpi/fw_registry.h
#
# What is intentionally left behind
#   linuxkpi_80211* linuxkpi_cfg80211* linuxkpi_txq* linuxkpi_wiphy_work*
#   lkpi_rxtrace.c lkpi_census.c lkpi_tcp_trace.c (headers kept; inline no-ops)
#   usb/lkpi_usb_cherryusb.* usb/lkpi_usbh_class.* usb/lkpi_usbh_modeswitch.*
#   pci/ sdio/ fw/ (firmware blobs)
set -eu

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
SRC="$ROOT/../../../project_rea_wcam/freewificam"
PIN="fdceccb95dc85c70229709973ffcd150e643c7cd"
CHECK=0

while [ $# -gt 0 ]; do
	case "$1" in
		--from) SRC="${2:?}"; shift 2 ;;
		--check) CHECK=1; shift ;;
		-h|--help) sed -n '2,30p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) echo "unknown argument: $1" >&2; exit 2 ;;
	esac
done

[ -d "$SRC/components/linuxkpi/rtos" ] || { echo "source not found: $SRC" >&2; exit 2; }
have="$(git -C "$SRC" rev-parse HEAD 2>/dev/null || true)"
[ "$have" = "$PIN" ] || { echo "source pin $have != $PIN" >&2; exit 2; }
[ -z "$(git -C "$SRC" status --porcelain --untracked-files=no)" ] || {
	echo "source tree has local edits; refusing to import" >&2; exit 2;
}

if [ "$CHECK" = 1 ]; then
	[ -f "$ROOT/linuxkpi/PROVENANCE.md" ] || { echo "not imported yet" >&2; exit 1; }
	echo "import pin ok: $PIN"
	exit 0
fi

# The target must be exactly this repository's linuxkpi directory.
case "$ROOT" in
	*/cherryusb_rk3568/wifi-stack-rtos) ;;
	*) echo "refusing: ROOT is not the wifi-stack-rtos checkout: $ROOT" >&2; exit 2 ;;
esac
rm -rf "${ROOT:?}/linuxkpi"
mkdir -p "$ROOT/linuxkpi"

cp -a "$SRC/components/linuxkpi/rtos/include" "$ROOT/linuxkpi/include"
cp -a "$SRC/components/linuxkpi/rtos/skbuff" "$ROOT/linuxkpi/skbuff"
mkdir -p "$ROOT/linuxkpi/usb"
for f in linuxkpi_core.h linuxkpi_impl.h linuxkpi_core.c linuxkpi_compat.c \
	 linuxkpi_netdev.c linuxkpi_osdep.c linuxkpi_platform_target.c \
	 lkpi_census.h lkpi_rxtrace.h lkpi_tcp_trace.h linuxkpi_txq_audit.h; do
	cp -a "$SRC/components/linuxkpi/rtos/$f" "$ROOT/linuxkpi/$f"
done
for f in linuxkpi_usb.c linuxkpi_usb.h lkpi_usb_backend.h; do
	cp -a "$SRC/components/linuxkpi/rtos/usb/$f" "$ROOT/linuxkpi/usb/$f"
done
cp -a "$SRC/components/linuxkpi/fw_registry.h" "$ROOT/linuxkpi/fw_registry.h"
cp -a "$SRC/components/linuxkpi/rtos/fw_registry_rtos.c" "$ROOT/linuxkpi/fw_registry.c"

python3 - "$ROOT" <<'PY'
import os, re, sys
root = sys.argv[1]
inc = os.path.join(root, "linuxkpi", "include")

# 1) Remove the substitute 802.11 faces. The real GPL headers (external/linux)
#    must be the only definition of these names for the stack translation units;
#    leaving a BSD substitute on the include path would silently shadow them.
remove = [
    "net/cfg80211.h", "net/mac80211.h", "net/regulatory.h",
    "linux/ieee80211.h", "linux/nl80211.h", "linux/ip.h",
]
for rel in remove:
    p = os.path.join(inc, rel)
    if os.path.exists(p):
        os.unlink(p)

# 2) netdev shim: the only cfg80211 consumer was the net80211 bridge's wiphy
#    lookup; this project's cfg80211 is the real stack, so the shim stops at
#    the net-device face.
p = os.path.join(root, "linuxkpi", "linuxkpi_netdev.c")
s = open(p).read()
s = s.replace('#include <net/cfg80211.h>\n', '')
start = s.find('struct net_device *\nlkpi_netdev_by_wiphy')
if start >= 0:
    end = s.find('\n}\n', start)
    if end < 0:
        raise SystemExit("cannot find lkpi_netdev_by_wiphy end")
    s = s[:start] + s[end + 3:]
open(p, 'w').write(s)
PY

# 3) ulog vocabulary: the baseline carried third-party uLog (MIT) only for its
#    level enum; the body is not needed by linuxkpi.
cat > "$ROOT/linuxkpi/include/ulog.h" <<'EOF'
/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Minimal uLog vocabulary required by linuxkpi_impl.h / linuxkpi_core.c.
 * The upstream baseline linked the MIT uLog implementation; linuxkpi only
 * names the severity levels here, and the image's console sink owns the
 * formatting. Values follow uLog's ascending severity order.
 */
#ifndef ULOG_H
#define ULOG_H

typedef enum {
	ULOG_DEBUG_LEVEL = 0,
	ULOG_INFO_LEVEL,
	ULOG_WARNING_LEVEL,
	ULOG_ERROR_LEVEL,
	ULOG_CRITICAL_LEVEL
} ulog_level_t;

#endif /* ULOG_H */
EOF

# 4) Record provenance and the local divergences.
python3 - "$ROOT" "$SRC" "$PIN" <<'PY'
import hashlib, os, sys
root, src, pin = sys.argv[1], sys.argv[2], sys.argv[3]
lk = os.path.join(root, "linuxkpi")
files = []
for dirpath, dirnames, filenames in os.walk(lk):
    dirnames.sort()
    for fn in sorted(filenames):
        p = os.path.join(dirpath, fn)
        rel = os.path.relpath(p, root)
        h = hashlib.sha256(open(p, 'rb').read()).hexdigest()
        files.append((rel, h))
with open(os.path.join(lk, "PROVENANCE.md"), "w") as f:
    f.write(f"""# linuxkpi — provenance

| Item | Value |
|---|---|
| Upstream | `../project_rea_wcam/freewificam` (`components/linuxkpi/`), pin `{pin}` |
| License | BSD-3-Clause (first-party clean-room Linux API face of the prior line) |
| Import | {len(files)} files, baseline bytes copied by `tools/import-linuxkpi.sh` |
| OS backend | the board's CMSIS-RTOS2 facade (`os/cmsis2/cmsis2.h`) |
| Consumer | mac80211/cfg80211/rtw88 on FreeRTOS (this repo), not net80211 |

The baseline is the prior line's RTOS linuxkpi: the service core (workqueue,
timers, RCU, locks, completion, tasklets, memory), the net-device face, the
skb pool, the firmware registry and the Linux USB URB engine. It was imported
verbatim except for the divergences in `DIVERGENCES.md`.

## Files

| File | sha256 |
|---|---|
""" + "\n".join(f"| `{rel}` | `{h}` |" for rel, h in files) + "\n")
    f.write("""
## Re-deriving

```sh
tools/import-linuxkpi.sh --from ../project_rea_wcam/freewificam
tools/import-linuxkpi.sh --check
```
""")
PY

cat > "$ROOT/linuxkpi/DIVERGENCES.md" <<'EOF'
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
EOF

echo "imported $PIN into $ROOT/linuxkpi"
echo "files: $(find "$ROOT/linuxkpi" -type f | wc -l)"
