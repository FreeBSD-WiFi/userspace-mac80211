# Design rules

These are the deliberate constraints of this repository.  A change that
violates one needs a recorded reason, not just a commit.

## Licence and provenance

- Do not commit firmware or credentials.  GPL source/headers live only in
  `linux-wireless/` and `linuxkpi-gpl/`, imported at their recorded provenance
  (`docs/PATCH-POLICY.md`), with host-port deltas permitted only where that
  policy and `linux-wireless/README.md` record them.
- Do not paste a GPL file into a different directory, a test fixture or a
  document outside those two locations.
- Do not modify the GPL tree for a diagnostic or an unapproved change.  Use a
  scratch copy for diagnostics and record the observation; approved host-port
  deltas follow `docs/PATCH-POLICY.md` and `linux-wireless/README.md`.
- Do not put a station or AP passphrase in git, in a test, or in a build input.
- Do not flatten the two supplicant vendor repositories into this repository.
  They are independent submodules that keep the complete upstream hostap
  history; this repository's changes are commits on top of that history, and
  the submodule pointer is updated with them.

## Architecture

- Do not reimplement the 802.11 stack.  The real `cfg80211`/`mac80211` runs
  here; replacing a piece with a stub breaks the premise of the project.
- Do not bypass the Linux driver model.  The driver is probed through the Linux
  `usb_driver` path; calling a driver probe function directly is a dead end.
- Do not link device drivers into the host executable.  Drivers are separate
  shared objects loaded from the driver directory through the module API in
  `host/wifi_driver_plugin.h`.
- Do not change the libusb seam casually.  It is the one interface the USB
  backend implements; a change is an interface decision, with a migration note.
- Do not add a second profile-configuration channel.  Values live in `Kconfig`
  and the profile defconfig; the generated header is force-included.
- Do not make a kernel `net_device` or a kernel nl80211 socket a requirement.
  The kernel-visible interface is the TAP; external tools see the TAP.
- Keep the station supplicant in a separate process.  The control/event plane
  and the EAPOL data plane between `wifi-host` and `wpa_supplicant` are
  Unix-domain sockets; do not link wpa_supplicant back into `wifi-host`.  Use
  the standard upstream wpa_supplicant control interface (`wpa_cli`) for
  external control instead of adding a private host-facing CLI.
- Do not add an embedded-target build path back to the tree.  This repository
  builds host userspace programs only.

## Measurement

- Do not publish a number without the commands, console evidence, binary
  identity and run index, and without saying which host, adapter and peer
  produced it.
- Do not turn a plausible mechanism into a causal sentence before it is
  measured.  Say "measured X; the mechanism is unverified; the next probe is Y".
- Do not compare numbers across CPUs, access points, peers or days without
  saying so.
- Do not tune parameters before the measurement method itself has been shown to
  be sound.

## Engineering

- Do not paper over a stall or a lost completion by widening a timeout; find
  the layer that stopped and name it.
- Do not edit generated files (`build/<host-build>/config/...`).  Edit the
  defconfig or the generator.
- Do not add a silent fallback that makes a wrong configuration look like a
  working one; fail loudly with a message that says what to do.
- Do not reformat unrelated code in a change that is about behaviour or
  documentation.
- Do not leave the tree dirty after a round: generated output under `build/` is
  ignored, but source, docs and profiles are committed.
