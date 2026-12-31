# Contributing

This repository builds the Linux wireless stack as host userspace programs for
Linux and FreeBSD.  The real `cfg80211`/`mac80211` core and the `rtw88` driver
are history submodules under `linux-wireless/` (the driver repository is a
nested `drivers/` submodule), the BSD LinuxKPI compatibility layer and its 18
GPL used-surface headers are under `linuxkpi/` and `linuxkpi-gpl/`, and the
host software lives under `host/` and `ports/`.

## Before you start

- The Linux wireless and supplicant repositories are submodules.  Clone with
  `--recurse-submodules` or run `git submodule update --init --recursive`.
- Read [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) and
  [`docs/BUILD.md`](docs/BUILD.md).
- Read [`docs/DESIGN-RULES.md`](docs/DESIGN-RULES.md).
- A host role is a **profile**: edit `configs/<profile>.defconfig`, never add a
  command-line macro for a profile value.
- Do not commit firmware, an image, a passphrase or any other credential.
- Keep new first-party files BSD-3-Clause and keep GPL files in their allowed
  directories and submodules.

## Build and test

```sh
make -C host -j"$(nproc)"      # FreeBSD: gmake
make check                     # static gates + both builds + host regression
make check-static              # static gates only
tools/ci.sh host               # what public CI runs
```

On FreeBSD use `gmake`.  `tests/host/hostap-runtime` is the host AP runtime
regression; run `make tests` after building the host AP objects.  A real-radio
change needs a bench run separate from these gates.

## Commit messages

Subject format:

```text
<prefix>: <lowercase imperative description>
```

Prefixes: `wifi:` for code, build and configuration; `docs:` for README and
documentation pages; `runs:` for a recorded bench/measurement record;
`skills:` for process documents.  Merge and revert commits are exempt from the
format.  The message must fit in 72 characters and must not end with a period.
The subject check is run by the CI workflow and can be installed locally with
`make hooks`.

## What not to do

- Do not modify the `linux-wireless` or nested `drivers` sources in place.  A
  change there is a commit in the respective history repository, with its
  provenance update and review; update the submodule pointer in the same
  change.  First-party overrides belong in `ports/gpl-shim/` or the LinuxKPI
  layer.
- Do not flatten or edit the vendored `third-party/wpa_supplicant/` or
  `third-party/hostapd/` repositories outside their own git history.  A change
  is a commit in the vendor repository with its mechanism and the failure it
  prevents, plus the submodule pointer update in this repository's same change.
  Run the two vendor-repository gates.
- Do not commit generated files under `build/`; edit the defconfig or generator.
- Do not add a board, target-image or embedded-OS build path.  This repository
  builds host userspace only.
