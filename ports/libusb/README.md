# ports/libusb

The first-party **libusb interface** (ADR-0005): the RTOS implementation of
the stable `lkpi_usb_be_ops` seam plus the libusb class hook that turns a
BSP libusb device into the Linux `usb_device`/`usb_interface` view the driver
registry probes.

| File | Role |
|---|---|
| `lkpi_usb_libusb.c` | `submit_urb` / `kill_urb` / `control_transfer` over the BSP libusb API; async slot pool, sync lane, ZLP chain, error mapping |
| `lkpi_usbh_libusb.c` | enumerate/open/claim, build the Linux view + engine port/endpoints, `lkpi_usb_device_bind`, `lkpi_usb_probe_drivers` |
| `lkpi_usb_libusb.h` | the backend context, endpoint context and public attach/detach |
| `lkpi_clockid.h` | newlib/KPI `clockid_t` collision workaround (KPI's typedef is renamed only while its header is parsed) |

The CherryUSB class hook (`liblinux80211/bus/lkpi_usbh_class.c`) is the shape
reference; its CherryUSB calls are replaced by libusb calls. The userspace
HAL's `port/posix/usb_libusb.c` is the behavioral reference for the backend;
it is not copied because it is POSIX/thread based.

## Host test

`tests/host/libusb-backend/` compiles this backend against a fake libusb and
a pthread CMSIS facade:

```sh
make -C tests/host/libusb-backend
# libusb-backend: PASS (control/async/sync/kill/zlp)
```

## Board proof

The board image that links this directory is built by the stack's
`tools/build-image.sh` (Phase 4): BSP `libbsp.a` + KPI + GPL stack + this
port. Until then, the BSP's `rk3568-itx-usb-host` image remains the
enumeration/control proof; no claim is made that this backend has run on the
board.
