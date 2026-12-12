# patches/linuxkpi/ — recorded changes to the external BSD-3 LinuxKPI face

> **A record, not a second source tree.** `external/linuxkpi` is gitignored: it
> is materialized from the pinned reference checkout by
> `tools/split-linuxkpi.sh` and is not committed. This directory is how the
> stack repository carries the changes it needs on top of that pin. The clean
> pin manifest (`manifests/linuxkpi.tsv`) stays untouched — it describes the
> pin, not the patched tree.

| Item | Value |
|---|---|
| Source | `project_linux_wcam/freewificam`, face `components/liblinux80211` |
| Pin (base commit) | `57a7fb1307bba0c9b54279d915a348ea9274c009` |
| Materialize | `tools/split-linuxkpi.sh` (= `tools/fetch-linuxkpi.sh`) |
| Apply | `tools/apply-linuxkpi-patches.sh apply` (idempotent) |
| Verify | `tools/apply-linuxkpi-patches.sh --check` (tree == pin + series) |
| Revert | `tools/apply-linuxkpi-patches.sh --revert` |
| Licence | BSD-3-Clause; no file in this series changes a licence or adds GPL text |

## 1. The series carried here

| Patch | Subject | Files | Why |
|---|---|---|---|
| `0001-usb-two-slot.patch` | `feat(linuxkpi): two-slot USB endpoint pipeline behind LKPI_USB_EP_DEPTH` | `bus/usb.c`, `bus/linuxkpi_usb.h` | the engine kept one Linux urb in flight per async endpoint, so the second submission never reached the controller and the BSP xHCI port's pending-URB slot stayed empty; the depth-2 arm keeps two slots per bulk/interrupt endpoint (own backend transfer, own in-flight urb, own completion result) and a two-entry done ring, filled by one `lkpi_usb_kick()` pass |
| `0002-unanchor-lock-recheck.patch` | `fix(linuxkpi): re-check urb->anchor under the anchor lock before list_del` | `bus/usb.c` | ADR-0008: `usb_unanchor_urb()` read `urb->anchor` outside the anchor lock; kill/reset and the drain's delivery could both read it non-NULL and the second `list_del` wrote through `LIST_POISON` (board-measured fatal `FAR=0xb4b4b4bc`, ADR-0008). The re-check under the lock makes a concurrent second unanchor a no-op; the put stays under the lock so the anchor reference is dropped once |

### 0001 notes (depth 1 is the control arm)

- `LKPI_USB_EP_DEPTH` is a compile-time depth, default **1**. Depth 1 compiles
  the historical single-slot path unchanged: one backend transfer, one
  in-flight urb, one completion slot, same stats, same code paths. This is the
  control side of the board A/B.
- Depth 2 applies to bulk/interrupt endpoints only. ep0 and the synchronous
  lane (`complete == NULL`) keep the strict one-at-a-time path.
- The completion callback names the **slot** (`struct lkpi_usb_slot *`, a
  persistent BSS object), not the endpoint, and re-validates that the slot is
  still `LKPI_Q_INFLIGHT` before claiming — the duplicate-claim latch is
  unchanged.
- Claim protocol: `inflight + done_count <= LKPI_USB_EP_DEPTH`, so a completion
  always finds a ring entry and the drain never overwrites an undelivered
  result. A claim refused by that bound is the endpoint's natural backpressure
  and is counted in the new trailing `done_full` stat (0 on the depth-1 arm).
- `lkpi_usb_kick()` fills every free slot from the FIFO before returning, so
  the second submit reaches the adapter while the first transfer is still
  active; the BSP libusb adapter starts it (the port parks it as the pending
  URB) instead of queueing it in software.
- `lkpi_usb_ep_stats.in_flight` becomes the count of busy slots (2 = one at the
  controller, one pending). Every field the app and the host tests read keeps
  its name and meaning; `done_full` is appended, not substituted.
- The stack Makefile passes `-DLKPI_USB_EP_DEPTH=$(USBINFLIGHT)` (`USBINFLIGHT`
  is part of the flag stamp and the boot identity line); the arm is 1 or 2.
- `CONFIG_LKPI_CENSUS`'s time partition (`svc`/`gap` histograms) is a
  single-in-flight instrument: at depth 2 the two transfers overlap and the
  endpoint-level stamps are only approximate. The byte/completion ledger and
  the per-endpoint stats stay valid, and the delivery images compile the census
  out; do not read the depth-2 partition as a service-time measurement.

### 0002 notes (ADR-0008)

The minimal fix named by `docs/decisions/0008-kpi-urb-lifecycle-race.md`:
re-check `urb->anchor` under `anchor->lock` before `list_del`, clear the
pointer and `usb_put_urb()` inside the same lock. A concurrent second
`usb_unanchor_urb()` now does nothing instead of deleting an already-poisoned
node. The first-party trigger avoidance (the board `--keepalive`, ADR-0008
option A) stays in place; this patch is the root fix, not a replacement for
the CHU-line stall work.

## 2. Commands

```sh
cd cherryusb_rk3568/wifi-stack-rtos

tools/apply-linuxkpi-patches.sh apply       # materialize pin (tools/split-linuxkpi.sh
                                            # first if needed), then apply series
tools/apply-linuxkpi-patches.sh --check     # PASS/FAIL + the exact patch list
tools/apply-linuxkpi-patches.sh --revert    # back to the clean pin
```

`--check` copies the tree, reverses the series and runs the authoritative
clean-pin check (`tools/split-linuxkpi.sh --check`) against the copy, so "the
tree is the pin plus these patches" is proven by the same per-file hash rule
that builds the tree, including the GPL overlay and the Linux-header checks.
No `manifests/linuxkpi.tsv` row is changed.

### Build integration

- `make kpi` / `make gpl` run `linuxkpi-patches` (the idempotent `apply`)
  before any KPI translation unit compiles: `make fetch` + `make image` is
  reproducible on a fresh tree, and an already-patched tree costs one dry-run.
- `make check` verifies the tree as pin + series when `patches/linuxkpi/*.patch`
  exists (the license gate calls `apply-linuxkpi-patches.sh --check`); with no
  patch present it falls back to the clean-pin manifest check.
- `make host-tests` builds the engine at the default depth 1, so the mock
  engine keeps its historical single-slot contract; the depth-2 arm is the
  board A/B (`USBINFLIGHT=2`).

## 3. Regenerating the series

The patches are `git format-patch --no-signature` output produced in a scratch
git repository whose base commit is the **clean pin** (the tree
`tools/apply-linuxkpi-patches.sh --revert` leaves behind), one commit per
change. The external tree is never committed here; only the exported diffs are.

Skeleton for a new patch:

```sh
tmp=$(mktemp -d)
git -C "$tmp" init -q
git -C "$tmp" config user.name kevinacoder
git -C "$tmp" config user.email kevinloudi@foxmail.com
mkdir -p "$tmp/repo"

# base: the clean pin exactly as split-linuxkpi.sh materializes it
tools/apply-linuxkpi-patches.sh --revert
cp -a external/linuxkpi/. "$tmp/repo/"
git -C "$tmp/repo" add -A
git -C "$tmp/repo" commit -q -m "pin 57a7fb13"

# replay the recorded series as commits (copy the whole tree per state)
for p in patches/linuxkpi/0*.patch; do
	patch --fuzz=0 -p1 -d external/linuxkpi -i "$p"
	cp -a external/linuxkpi/. "$tmp/repo/"
	git -C "$tmp/repo" add -A
	git -C "$tmp/repo" commit -q -m "$(sed -n 's/^Subject: \[PATCH[^]]*\] //p' "$p")"
done

# make the change in external/linuxkpi, copy the tree in, commit it, export:
cp -a external/linuxkpi/. "$tmp/repo/"
git -C "$tmp/repo" add -A
git -C "$tmp/repo" commit -q -F /tmp/commit-msg
git -C "$tmp/repo" format-patch -1 --no-signature --stdout \
	> patches/linuxkpi/000N-<topic>.patch
tools/apply-linuxkpi-patches.sh --check        # tree == pin + series
```

(The clean-pin check must be re-run at the end; the commit headers already in
`0001`/`0002` are the message template.)

Rules: one concern per patch, numbered `NNNN-<topic>.patch`; no machine names,
board addresses, run identifiers or local paths in the diff or the message; the
series must reproduce the tree byte-for-byte (`--check`) and `make check` must
pass.
