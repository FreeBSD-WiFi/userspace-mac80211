# Architecture

This repository builds one FreeRTOS image that runs the real Linux wireless
stack.  The image is assembled from four layers with two clearly owned
boundaries: a licence boundary (what may be committed) and a C-ABI boundary
(the libusb seam).  This page describes those layers, the seam's contract and
the two backends that implement it.

## The four layers

```
+------------------------------------------------------------------+
| cases                     apps/*                                 |
|   probe / scan / full scan / join / throughput                    |
+------------------------------------------------------------------+
| GPL wireless stack        cfg80211 + mac80211 + rtw88             |
|   fetched at a pin, never committed                               |
+------------------------------------------------------------------+
| LinuxKPI compatibility    BSD layer + the KPI USB engine          |
|   fetched at a pin (BSD-3/Apache/MIT per file)                    |
|   the USB engine calls lkpi_usb_be_ops down into the backend      |
+------------------------------------------------------------------+
| backends                  ports/libusb        ports/usb-cherryusb|
|   this repository; the stable seam implementation                 |
+------------------------------------------------------------------+
| board / controller        BSP repository: CherryUSB -> xHCI/EHCI |
+------------------------------------------------------------------+
```

The cases own the output and the phase logic: every post-boot line goes
through the single timestamped, levelled sink in
[`LOGGING.md`](LOGGING.md), together with LinuxKPI, hostap and the BSP USB
glue output.  The wireless stack is genuine
Linux code; it is not reimplemented here.  The LinuxKPI compatibility layer is the small
compatibility surface that lets that code exist outside Linux.  The backend is
the only part that talks to the board's USB stack, and it does so through the
`lkpi_usb_be_ops` function table.

## The libusb seam (`lkpi_usb_be_ops`)

The seam lives in the fetched LinuxKPI layer and is implemented in this
repository.  It is the one interface a new backend has to provide; a change to
it is an interface change, not an implementation detail.

| Operation | Called from | Context | Contract |
|---|---|---|---|
| `submit(urb)` | driver probe / RX re-arm / TX | task, or softirq-style context | queues one URB; returns 0 or a negative errno; completion is delivered later through the done path, never from inside the call |
| `kill(urb)` | driver teardown, reset | task | cancels an in-flight URB and waits (bounded) for its completion path to finish; must not deadlock with the drain thread |
| `control(...)` | enumeration, class requests | task | synchronous control transfer; returns the byte count or a negative errno |
| completion delivery | engine drain thread | the engine's completion thread | the backend hands finished URBs back to the engine, which runs the driver callback; no driver code runs on the interrupt |
| poll seam (optional) | engine's outstanding-transfer fallback | task | thread-context opportunity to finish a completion the controller never delivered |

Two consequences that shaped the code:

- **Completion lifetime is asynchronously owned.**  A URB may be cancelled and
  completed interchangeably; the seam's cleanup rules live in
  `docs/DESIGN-RULES.md` and the backend's state machine.
- **The engine's staging geometry matters.**  A transfer buffer that crosses a
  controller chunk boundary can be split into two transfer descriptors; see the
  staging alignment symbol in `docs/CONFIGURATION.md`.

The exact operations, their return conventions and the context each may be
called from are declared in the fetched seam header.  The backend sources are
the reference implementation:

- `ports/libusb/lkpi_usb_libusb.c` - seam implementation over the BSP's libusb
  adapter; the main line.
- `ports/libusb/lkpi_usbh_libusb.c` - the USB class hook: enumeration, interface
  claim, building the Linux `usb_device`/`usb_interface`, driver probing.
- `ports/usb-cherryusb/` - the direct CherryUSB backend (same seam, A/B line).

## Threads and memory

| Thread / context | Role |
|---|---|
| controller interrupt | acknowledges the controller event and hands work to the engine; never runs driver code |
| engine completion thread | drains completed URBs, runs driver callbacks (including receive re-arm) |
| TCP/IP thread (lwIP) | the stack's own receive/transmit path |
| case thread | the image's main state machine and console output |
| IDLE | the board is expected to be mostly idle outside transfers |

The image uses fixed pools, not a general heap, for the receive path: the skb
pool geometry is a configuration symbol, and the closure/allow-list gates exist
because the final link must resolve every symbol at build time.  The wireless
stack's own thread can sleep; the completion thread must not.

## Configuration boundary

`Kconfig` describes **this repository's** build and runtime options: backend,
USB geometry, memory geometry, which case is compiled, and the diagnostic
instruments.  It does not describe the wireless stack's feature set: that is a
fixed configuration of the pinned component, carried by
`manifests/config-mac80211.h`.  The two macro namespaces are disjoint, and
`tools/build/kconfig-gen.py` refuses a generated header that redefines a name
from the pinned header.

An image is identified by its profile and the hash of its generated
configuration; the hash is printed in the boot fingerprint and recorded in
`build/image-manifest.json` together with the pins and the image sha256.

## Where the pieces live

| Concern | Path |
|---|---|
| backend implementations and class hook | `ports/libusb/`, `ports/usb-cherryusb/` |
| mac80211 netdev to lwIP netif bridge | `ports/netdev/` |
| FreeRTOS glue (clock, hooks, type compat) | `ports/freertos/` |
| cases and shared station bring-up | `apps/` |
| firmware blob generation | `tools/gen-firmware.py` (input fetched by `tools/fetch-firmware.sh`) |
| closure allow-lists | `manifests/undefined.allow*` |
| host tests | `tests/host/` |
