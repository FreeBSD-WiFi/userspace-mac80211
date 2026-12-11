# ports/usb-cherryusb

The first-party **direct CherryUSB backend** of the linuxkpi USB seam
(`lkpi_usb_be_ops`), plus the wlan class hook that turns a CherryUSB hubport
into the Linux `usb_device`/`usb_interface` view the driver registry probes.

| File | Role |
|---|---|
| `adapter.c` | `submit_urb` / `kill_urb` / `control_transfer` over `usbh_submit_urb` / `usbh_kill_urb` / `usbh_control_transfer`; static non-cacheable stage; one completion from the controller context; directional counters |
| `lkpi_usbh_class.c` | wlan-only `usbh_class_info` (vendor class 0xff/0xff/0xff); builds the Linux view over `usbh_hubport`, binds the engine port, runs `lkpi_usb_probe_drivers()` |
| `lkpi_usb_cherryusb.h` | stage geometry and the adapter's named counters |
| `README.md` | this file |

## Source and license

The shape is taken from the sibling libre line
`project_linux_wcam/freewificam` at pin `57a7fb13` (BSD-3-Clause):

- `components/liblinux80211/ports/usb-cherryusb/adapter.c`
- `components/liblinux80211/bus/lkpi_usbh_class.c`

It is **adapted, not copied**: that line's CherryUSB revision differs from this
BSP's pin (`8de1d6a6`, CherryUSB 1.6.1), and the differences are load-bearing:

| Sibling | This repository |
|---|---|
| `usbh_bulk_urb_fill()` / `usbh_int_urb_fill()` take `struct usb_endpoint_descriptor *` | take `struct usbh_endpoint *`; the class hook stores `be_ep.hcpriv = &alt->ep[i]` (double indirection) and the adapter reads `ep->ep_desc` |
| `struct usbh_urb` has `data_toggle` | it does not; the toggle lives on `struct usbh_endpoint` and is synchronised with the engine's `be_ep` |
| ep0-probe, aggregate snapshot, controller report helpers | no consumer in this image; not carried |

The Linux view is built the way the sibling's `lkpi_usbh_class.c` builds it, but
trimmed to the wlan consumer (the mass-storage and CD-ROM/modeswitch hooks are
not part of this build). The class triple `0xff/0xff/0xff` is the measured
interface 2 of the bench RTL8822BU (`runs/stack/2026-12-10-s4-e2`).

No GPL content belongs here; no file in this directory is copied from the
Linux kernel or from rtw88.

## Board proof

The direct image is built by `tools/build-image.sh` with
`BACKEND=cherryusb LIBUSB=0`; the legacy libusb path remains
`BACKEND=libusb LIBUSB=1`. The round's evidence lives under
`runs/rtw88/2026-12-11-s5-direct/`.
