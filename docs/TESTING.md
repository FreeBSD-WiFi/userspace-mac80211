# Testing

There are three tiers, and they answer different questions.  A number from one
tier is not evidence for another.

| Tier | Command | Answers | Needs |
|---|---|---|---|
| static | `./make.rtos check-static` | do the configuration, licence boundary, documentation and gates agree with the tree? | python3 and git only |
| build | `./make.rtos check` / `tools/ci.sh full` | does every first-class profile build and link, and does the image pass its gates? | firmware blobs, aarch64 toolchain, BSP checkout |
| bench | the lab harness | did the radio actually join, scan and move bytes on the board? | the bench: board, AP, peer host, serial, TFTP |

Public CI runs the static tier.  The build tier runs in the lab because the
BSP, firmware blobs and station passphrase are not in this repository.  The
bench tier always runs in the lab.

## Static tier

`./make.rtos check-static` runs:

- `check-config` - every defconfig parses, renders deterministically, has help
  for every visible symbol, does not collide with the pinned stack's fixed
  configuration, the alias table matches its consumers, and the profile map is
  current;
- `check-license` - no tracked `external/`, tracked GPL confined to
  `linux-wireless/` and `linuxkpi-gpl/`, no GPL file in the BSD LinuxKPI tree,
  no back-reference from the BSP;
- `check-no-d` - no `-D` macro in a build input or in a dry-run compile/link
  command for the first-class profiles;
- `check-doc-links` - every relative Markdown link resolves inside the
  repository;
- `check-public-language` - no internal stage identifiers in the public
  documents;
- `check-repo-shell` - the files a public reader and a release need exist, and
  the profile map is current.

## Build tier

`./make.rtos check PROFILE=<name>` runs the licence gate, the closure check
(the undefined-symbol set must equal the backend's allow-list), the host tests,
then builds the profile and runs the image gates (no undefined symbol, size
budget, exactly one fingerprint naming the profile and its configuration hash,
no machine path).

`tools/ci.sh full` is the matrix form: every first-class profile is built from
clean, its image gates run, the no-`-D` dry run runs for the matrix, and the
delivery profile is built twice to prove the same bytes come out.

The host tests under `tests/host/` are the parts that can run without a board:

- `tests/host/sta-supplicant` - WPA2 key derivation known-answer tests, the
  4-way handshake state machine, MIC/replay rejection;
- `tests/host/libusb-backend` - the libusb backend's contract: control,
  asynchronous and synchronous transfers, kill semantics, zero-length packets,
  the completion census, the poll seam, recovery windows and backoff, the URB
  ledger.

They keep their own local `-D` values (a documented exception to the no-`-D`
rule: they are host programs, not images).  `./make.rtos host-tests` runs both.

## Bench tier

The bench harness is outside this repository.  It loads the image, drives the
AP/peer side, records the console and evaluates the acceptance windows.  A
bench conclusion in the project's records is only accepted with four things:
the exact commands, the full console transcript, the image fingerprint/sha256
and the boot index.

The diagnostic RTL8189FTV AP profiles are measured in this tier.  Open and
encrypted WPA2-PSK/CCMP are **separate images** (`AP_WPA2=n` vs `=y`, one
security mode per image); the bring-up profile (`AP_STOP_AFTER_A3=y`) checks
beacon, association, 4-way/key state, ARP and ping, while the A4 arm runs the
same six 30 s TCP windows as the station throughput profile with the
direction mapped to the AP role (AP->client `tcpdn*`, client->AP `tcpup*`).
The two profiles are not interchangeable: an open A4 result does not establish
the encrypted WPA2 AP, and vice versa.

Rules that matter when reading a number:

- A cold boot is the only valid boot; a warm reuse carries state from the
  previous case.
- A boot whose fingerprint does not name the profile and hash you built is
  invalid for that image.
- A run that ends early, loses its peer, or has a harness error is invalid, not
  a result; it is recorded as invalid and re-run.
- The comparison must be same-day, same bench, same peer; a number measured
  under another AP or CPU scenario is not interchangeable.
- Do not publish an unexplained causal sentence.  "Measured X; the mechanism is
  not verified; the next probe is Y" is the honest form.

## What each tier cannot tell you

- The static tier cannot prove an image works; it proves the tree is coherent.
- The build tier cannot prove link-time assumptions about the driver; only the
  board can.
- The bench tier cannot prove the tree is coherent for another profile; it
  measures one image on one bench at a time.
