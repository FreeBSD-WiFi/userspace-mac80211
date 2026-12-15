# Building and running an image

An image is built from one profile.  The build has three external inputs, all
fetched from recorded pins and never committed:

| Input | Environment | Fetched by |
|---|---|---|
| GPL wireless stack and driver (Linux tree) | `LINUX_KERNEL_DIR` (default `external/linux`) | `tools/fetch-linux.sh` |
| BSD LinuxKPI compatibility layer | `LINUXKPI_DIR` (default `external/linuxkpi`) | `tools/fetch-linuxkpi.sh` |
| Used-surface GPL header overlay | `LINUXKPI_GPL_DIR` (default `external/linuxkpi-gpl`) | same script |
| RTL8822B / RTL8821C firmware blobs | - | `tools/fetch-firmware.sh` (`--chip 8822b|8821c`) |
| Board support package | `BSP` (default the sibling directory) | separate repository |

## Prerequisites

- For a first checkout, [`../SETUP.md`](../SETUP.md) and
  `tools/setup-dev.sh` can clone the BSP and the pinned references, install
  the cross compiler and build this image in one command.  This document
  describes the underlying steps and the build itself.
- `aarch64-none-elf-gcc` / `-ar` / `-ld` / `-objcopy` on `PATH` (the gates also
  use `-nm` and `readelf`).
- Python 3 for the generators and gates.
- The BSP repository checked out next to this one on its `dev` branch
  (a sibling `cherryusb_rk3568/` is auto-detected, or
  `BSP=<dir>` points at it); the BSP may also contain this repository in the
  historical nested layout.
- The fetched trees.  The fetch scripts materialize from a local reference
  checkout (`--from <dir>`) because the project does not download multi-hundred
  megabyte trees implicitly; `tools/setup-dev.sh` clones those references at
  the pins for you.  The pins they verify are in `docs/PINS.md`.

## Fetch

```sh
tools/fetch-linux.sh --from <linux-reference-tree>     # GPL stack/driver/headers
tools/fetch-linuxkpi.sh --from <freewificam-checkout>  # BSD layer + GPL overlay
tools/apply-linuxkpi-patches.sh                         # patches on the LinuxKPI compatibility layer
tools/fetch-firmware.sh                                 # firmware blob
```

Every script has a `--check` mode; the build does not re-fetch anything by
itself.  `make fetch` runs all four steps with their defaults.  The KPI clean
pin check is `fetch-linuxkpi.sh --check`; after the patch series is applied
the matching check is `apply-linuxkpi-patches.sh --check`.  A standalone
checkout with references under `reference/` finds them; a custom location can
be selected by passing `--from` to the fetch/check commands or setting
`LINUXKPI_SRC`.  The trees are gitignored: `git ls-files external` must stay
empty, and the licence gate enforces it.

## The station passphrase

The join and throughput images need the bench AP's WPA2 passphrase as a build
input.  It is not a configuration value and is never committed:

```sh
install -m 0600 /dev/null build/sta_psk
printf '%s' '<passphrase>' > build/sta_psk
# or: export STA_PSK_FILE=/path/to/secret
```

`tools/gen-sta-psk.sh` turns the file into a generated header and refuses a
destination inside the tracked tree.  `./make.rtos check` and the image build
fail early when the file is missing.

## Build

```sh
./make.rtos list                                   # profiles and tiers
./make.rtos image PROFILE=rk3568-8822bu-tput       # one image
./make.rtos check PROFILE=rk3568-8822bu-tput       # full gate + image gates
```

`./make.rtos image` runs `tools/build-image.sh --profile <name>`, which:

1. generates the profile's configuration fragment;
2. builds the BSP library with the handshake values the profile asks for
   (backend, memory geometry, measurement switches) and verifies the handshake;
3. compiles the KPI, GPL and application objects and links the flat image;
4. runs the image gates (no undefined symbol, size budget, exactly one
   fingerprint naming the BSP profile and `wifi=<profile>+<config-hash>`, no
   machine path) and writes `build/image-manifest.json`.

Outputs (under `build/` unless `BUILD=<dir>` is set):

```
rtos.elf                 linked image
rtos.bin                 flat binary for the board
image-manifest.json      profile, config hash, pins, firmware hash, image sha256
config/<profile>/generated/{config.mk,config.h,manifest.json}
```

The inner `make image` target only links; it needs the BSP handshake file and
is not the public entry.

Incremental builds are expected to stay under a minute; a change to the
profile or the build files rebuilds the affected objects through the
configuration-hash stamp.

## Run it on the board

The bench is specific to this project (TFTP host, serial console, power
control); the general form is:

1. put `build/rtos.bin` where the board's TFTP server can read it;
2. power-cycle the board (a cold start is the only valid boot for a judgement);
3. in U-Boot, load the binary at `0xa000000` and verify its size/CRC32 against
   the local file;
4. `go 0xa000000`;
5. capture the whole console to a file.

The first console line is the image fingerprint:

```
image: fingerprint profile=<bsp-profile> sha=... compiler=... freertos=... wifi=<profile>+<config-hash>
```

A transcript whose first line does not name the profile and hash you built is
not evidence for that image.  Case-specific anchors are listed in
`docs/CONSOLE-EVIDENCE.md`; the cases print `PASS`/`FAIL` lines and a final
`END ok=<0|1> reason=<token>`.

## Troubleshooting

| Symptom | Cause / fix |
|---|---|
| `bsp-flags.mk missing` from `make image` | use `./make.rtos image` (or `tools/build-image.sh --profile`); the inner target needs the BSP handshake |
| `retired configuration environment variable(s)` | an old runbook still exports `APP=`/`SOAK=`/...; the image is configured by the defconfig, remove the export |
| `missing STA_PSK_FILE` | create `build/sta_psk` (0600) or set `STA_PSK_FILE` |
| `configuration generation failed` | run `./make.rtos list`, check `configs/<profile>.defconfig`, run `./make.rtos check-config` |
| `external/linux is not materialized` | run the fetch scripts |
| fingerprint does not name your profile | the BSP library or the image came from another build directory; rebuild through `tools/build-image.sh` |
| link fails on an undefined symbol | the closure allow-lists are for a specific backend; see `manifests/undefined.allow*` and `docs/PATCH-POLICY.md` |
