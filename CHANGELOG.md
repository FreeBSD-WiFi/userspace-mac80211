# Changelog

All notable changes to this project are recorded here.  The format follows the
spirit of Keep a Changelog; versions are this project's own.  The GPL wireless
stack and driver are fetched from their pins and are not part of these releases.

## [Unreleased]

The first release cut from this repository is pending.  The entries below are
the work that is ready; the version is `VERSION`; the release procedure is added with that release.

### Added

- **Configuration by profile.**  `Kconfig` + one defconfig per image under
  `configs/`; the generated `build/config/<profile>/generated/{config.mk,
  config.h,manifest.json}` is the only configuration channel.  A compile or
  link command carrying a `-D` macro is rejected by `tools/check-no-d.sh`.
  `./make.rtos list/config/menuconfig/savedefconfig` is the entry.
- **Eight profiles**: five first-class images (throughput, join, throughput on
  the direct-CherryUSB backend, scan, full scan) and three diagnostic images
  (fault-witness soak, forced-kill, phantom-TD trigger surface).
- **Image identity**: the boot fingerprint names the profile and the
  configuration hash (`wifi=<profile>+<hash>`), and
  `build/image-manifest.json` records the pins, firmware hash and image
  sha256.  The build also refuses a BSP library built for another backend.
- **Public repository shell**: `LICENSE` (BSD-3-Clause), `LICENSES.md` (the
  licence of every unit and the external pins), `VERSION`, this changelog,
  `SECURITY.md`, `CONTRIBUTING.md`, issue/PR templates and `docs/`.
- **Documentation**: architecture (including the `lkpi_usb_be_ops` seam
  contract), build/run instructions, configuration reference, profile map,
  patch policy, testing and licence boundary.
- **Gates**: `./make.rtos check-static` (no external trees, what public CI
  runs), `./make.rtos check` (full in-repo gate plus image gates),
  `tools/ci.sh full` (the lab matrix) and a commit-message hook.

### Changed

- The build entry is `./make.rtos`; `tools/build-image.sh --profile <name>` is
  the low-level full-image builder.  The old environment levers
  (`APP=… BACKEND=… SOAK=…`) fail loudly with a pointer to the defconfig
  instead of silently building a different image.
- The Makefile no longer contains per-arm `?=` blocks, `$(error)` checks or
  `-D` concatenation; dependencies (diagnostic-arm prerequisites, case
  dependencies) are Kconfig `depends on`/`select` relations.
- `README.md` is now the English public entry; `README_zh.md` is its Chinese
  mirror.
