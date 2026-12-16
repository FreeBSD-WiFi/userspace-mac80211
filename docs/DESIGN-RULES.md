# Design rules

These are the deliberate "do not"s of this repository.  Most of them cost a
round of debugging when they were learned; a change that violates one needs a
decision recorded in the private ledger, not just a commit.

## Licence and provenance

- Do not commit vendor firmware or lab credentials.  GPL source/headers live
  only in `linux-wireless/` and `linuxkpi-gpl/`, imported verbatim at their
  recorded provenance (`docs/PATCH-POLICY.md`).
- Do not paste a GPL file into a different directory, a test fixture or a
  document outside those two locations.
- Do not modify the GPL tree, even for a diagnostic.  Use a scratch copy and
  record the observation.
- Do not put the station passphrase or any credential in git, in a test, or in
  an image.

## Architecture

- Do not reimplement the 802.11 stack.  The real `cfg80211`/`mac80211` runs
  here; replacing a piece with a stub breaks the premise of the project.
- Do not bypass the Linux driver model.  The driver is probed through the Linux
  `usb_driver` path; calling a driver probe function directly is a dead end.
- Do not replace the real stack with a vendor FullMAC firmware path.  An
  opt-in FullMAC line on the real cfg80211 (the Linux in-tree rtl8189fs) is
  not a replacement and does not create a second cfg80211 control path.
- Do not change the libusb seam casually.  It is the one interface a backend
  implements; a change is an interface decision, with a migration note.
- Do not add a second configuration channel.  Values live in `Kconfig`; a
  compile or link command with `-D` is rejected.
- Do not hard-code a case name in the build.  A case selects the shared
  translation units it needs; the build reads the derived symbols.
- Do not make an instrument part of a delivery image.  Instruments live behind
  the diagnostic gate and have their own profile.

## Measurement

- Do not publish a number without the four pieces of evidence (commands,
  console, image identity, boot index) and without saying which profile and
  which bench produced it.
- Do not turn a plausible mechanism into a causal sentence before it is
  measured.  Say "measured X; the mechanism is unverified; the next probe is Y".
- Do not compare numbers across CPUs, access points, peers or days without
  saying so.
- Do not tune parameters before the measurement method itself has been shown to
  be sound.

## Engineering

- Do not paper over a stall or a lost completion by widening a timeout; find
  the layer that stopped and name it.
- Do not edit generated files (`build/config/...`, `build/image-manifest.json`).
  Edit the defconfig or the generator.
- Do not add a silent fallback that makes a wrong configuration look like a
  working one; fail loudly with a message that says what to do.
- Do not reformat unrelated code in a change that is about behaviour or
  documentation.
- Do not leave the tree dirty after a round: generated output under `build/` is
  ignored, but source, docs and profiles are committed.
