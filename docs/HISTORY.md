# History

This page records why the tree has its current shape.  It is a narrative, not a
contract; the current rules are in the other documents.

## The wireless stack started inside a sibling tree

The first version of the radio stack was imported together with the LinuxKPI
compatibility layer from the project's reference tree
(`project_rea_wcam/freewificam` at `fdceccb9`).  That tree kept the LinuxKPI
sources and headers in the repository.  The wireless stack itself was a
vendored copy of the Linux code, which conflicts with the licence boundary this
project wants.

The current model (decided in the private ledger's ADR-0005) moved both out:

- the GPL wireless stack, the driver and the GPL headers are fetched at a pin
  into `external/linux` and are read-only (zero patches);
- the BSD-3 part of the LinuxKPI layer is extracted from a pinned reference
  repository into `external/linuxkpi`, with the used-surface GPL headers in
  `external/linuxkpi-gpl`;
- this repository keeps only the first-party seam implementation, the class
  hook, the OS glue, the cases and the build.

The old tracked `linuxkpi/` directory is gone; it only exists in the git
history.  Anything that still refers to it is stale.

That model was superseded twice.  ADR-0013 brought the BSD LinuxKPI layer and
its 18 used-surface headers into this repository (`linuxkpi/`,
`linuxkpi-gpl/`).  ADR-0014 (2026-12-16) brought the GPL wireless stack, the
rtw88 driver, two Linux lib helpers and the compiled header closure into
`linux-wireless/`, ending the dependency on a Linux kernel source tree and on
the `external/linux` pin.  The GPL sources are kept verbatim; tracked GPL is
now confined to `linux-wireless/` and `linuxkpi-gpl/`.

## The configuration was command-line first

Until 2026-12 the image was configured by environment variables and make
variables: roughly forty settings, two layers of validation, a forty-field
stamp string as the only record of what a binary was built with, and a pile of
diagnostic switches in the same namespace as the delivery switches.  That is
how the project was brought up, but it is not maintainable as a public tree:
the set of images cannot be enumerated, the dependencies between switches were
hand-written error checks, and a stale command line could silently build a
different image than the one being discussed.

The 2026-12 refactor replaced that with `Kconfig` + one defconfig per profile +
a generated fragment.  Every image now records its profile and configuration
hash in the boot fingerprint, and a compile command carrying a `-D` is a gate
failure.  `configs/LEVERS.tsv` is the frozen record of the old settings and
their mapping; `docs/ARCHIVE-ARMS.md` lists the historical settings that were
not kept as profiles.

The first-class profiles are the images that existed as delivery targets before
the refactor: throughput on libusb, throughput on the direct backend, join,
scan and full scan.  The three diagnostic profiles keep the shapes that were
needed to investigate the receive-path stalls and the URB lifecycle question.

## What stayed the same

- The stable seam is still `lkpi_usb_be_ops`, implemented by
  `ports/libusb` (main line) and `ports/usb-cherryusb` (A/B).
- The GPL stack is still real `cfg80211`/`mac80211` + `rtw88`, now imported
  verbatim into `linux-wireless/` (provenance Linux `b98a1dfd4661`).
- The build still links the final image on this side, never in the BSP
  repository.
- The measurement discipline is unchanged: board numbers need the bench, the
  full console, the image identity and a boot index.
