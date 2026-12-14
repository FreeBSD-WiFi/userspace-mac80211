# wpa_supplicant-rtos (NXP) — this import

## Provenance

Pristine source: **https://github.com/nxp-mcuxpresso/wpa_supplicant-rtos**,
branch `release/25.06.00`, commit
`c21bbad35c072d53cec51f268029109893846a14` ("Update scr and delete unused
files", 2025-06-10).  Lineage: the FreeRTOS port of hostap published by NXP as
MCUXpresso SDK middleware.  The tree carries both halves: the STA supplicant
(`wpa_supplicant/`, `src/rsn_supp/`) and hostapd's AP MLME (`hostapd/`,
`src/ap/`).

Imported: the whole tree except `port/` — `src/`, `wpa_supplicant/`,
`hostapd/`, `freertos/`, `Kconfig`, `CMakeLists.txt`, `LICENSE`, `README.md`,
`scr.txt` — 898 files, with upstream's directory layout unchanged.

Not imported: `port/` — 22 files of mbedtls/KSDK hardware-crypto glue
(`port/mbedtls/ksdk/*_alt.c`, `wpa_supp_*_mbedtls_config.h`) for the NXP SDK's
accelerator.  This port runs `CONFIG_WPA_SUPP_CRYPTO=0` with hostap's internal
crypto, so nothing in it is referenced; adding it would also pull an Apache-2.0
mbedtls dependency into an image that does not use it.

The directory is named after its upstream project (`wpa_supplicant-rtos`), not
`hostap`: this repository builds the STA role and the AP role from the same
tree, one role per image.

## Import path

The import was reconstructed from the verified reference checkout
`project_linux_wcam/freewificam` `third-party/wpa_supplicant-rtos/` at pin
`57a7fb13`, which records the same upstream commit and whose
`patches/MANIFEST.sha256` holds the upstream sha256 of every imported file.
The pristine payload was obtained by reverse-applying the recorded series in
that checkout, then re-verified against the manifest.

The reference import's eight patches are preserved byte-for-byte.  Its G2 STA
round also carried a `freertos/src/supp_main.c` fix that was not part of the
recorded series (the supplicant task yielded to itself in the eloop path,
stalling its own event loop).  That fix is required by this repository's STA
role and is recorded here as `patches/0009-supp_main-no-yield-from-the-eloop-task.patch`.
The manifest also lists the top-level `README.md` that the reference manifest
omitted; it is the same upstream file.

## Verification

`patches/MANIFEST.sha256` holds the sha256 of every imported file **as it is
upstream**.  `patches/*.patch` are this port's only changes, applied in order:

```sh
cd third-party/wpa_supplicant-rtos
for p in patches/0*.patch; do patch -p1 < "$p"; done
```

`tools/check-nxp-hostap.sh` (run by `make check`, `check-static` and
`tools/ci.sh full`) reverse-applies the series in a temporary copy and
compares every file to the manifest, so the tree and the series are verified
together.

| patch | why |
|---|---|
| 0001 includes: the `CONFIG_OS_LKPI` branch | errno/timeval/lwIP IP types/AF_*/IFNAMSIZ, no sockets, no NXP SDK headers, PSK-only feature set |
| 0002 build_config: `CONFIG_OS_LKPI` guard | the port config header owns every `CONFIG_*`; the SDK's `wifi_config_default.h` does not exist here |
| 0003 common: the `CONFIG_OS_LKPI` branch | plain libc stdio, no `fsl_debug_console.h`, endian helpers for aarch64 |
| 0004 drivers: register the lkpi driver | `wpa_driver_lkpi_ops` in `wpa_drivers[]`; the SDK's `driver_freertos` stays out of an LKPI image |
| 0005 eloop_freertos: no signals, no select | no POSIX signals on this port; `eloop_wait_for_read_sock` has no socket to wait on |
| 0006 supp_main: the AP entry | the AP image has no supplicant STA interface; `hostapd_get_interface()` must read an empty registry as NULL; the thread stack is the port's |
| 0007 os_freertos: `os_zalloc` zeroes | `OSA_MemoryAllocate` (pvPortMalloc) does not zero; a recycled block handed hostapd a `struct sta_info` with a stray AUTHORIZED bit |
| 0008 os.h: `os_reltime_sub` normalises | upstream has the borrow behind `#if 0`, leaving a negative usec; the AP's timeout math needs it |
| 0009 supp_main: do not yield from the eloop task | the STA supplicant task posts to its own event group; yielding/delaying there stalls the only task that can drain it (observed at the first periodic timeout) |
| 0010 supp_main: no file-backed EAP-SIM DB | the NXP default stores "unix:/tmp/hlr_auc_gw.sock"; this image has no filesystem and the flat image gate rejects machine paths. EAP-SIM is not configured, so the DB is absent |

`src/utils/radiotap.c` is upstream dual GPL-2.0/ISC by its own header.  It is
kept for upstream fidelity and is **not compiled** by any image; this image is
a station/AP MLME and does not need the radiotap parser.
