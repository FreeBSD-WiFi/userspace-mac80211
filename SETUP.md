# Development environment setup

This is the from-zero guide for building an image from this repository.  It
explains which repositories are needed, which branch/commit each one must be
on, how they depend on each other, and how to fetch and build with one command.

The short version, for a Linux x86_64 host with `git`, `make`, `gcc`,
`python3` and `curl`:

```sh
git clone -b dev https://github.com/KevinACoder/rtos-wifi-stack.git
cd rtos-wifi-stack
./tools/setup-dev.sh
```

That command clones the sibling BSP, materializes the pinned external trees,
installs a cross compiler if none is on `PATH`, builds the default
`rk3568-8822bu-scan` image and runs its build gates.  The output is
`build/rtos.bin` plus `build/image-manifest.json`.

## 1. Repositories and pins

There are three repositories and two fetched source references.  Only this
repository is cloned by hand; `tools/setup-dev.sh` handles the rest.

| Repository | Default URL | Branch | Pin / identity | Role |
|---|---|---|---|---|
| `rtos-wifi-stack` | `https://github.com/KevinACoder/rtos-wifi-stack.git` | `dev` | the commit you clone | this repository: Kconfig, first-party ports, cases, tools |
| `cherryusb_rk3568` | `https://github.com/KevinACoder/cherryusb_rk3568.git` | `dev` | `dev` head | BSP, board glue, FreeRTOS/lwIP platform, CherryUSB patches |
| `CherryUSB` | `https://github.com/KevinACoder/CherryUSB.git` | `master` | `8de1d6a62735cb9e830162a7a019993a3602a6d1` from the BSP `PIN` | upstream USB host stack; materialized inside the BSP |
| `linux` | `https://github.com/KevinACoder/linux.git` | `v7.3-rc2` | `b98a1dfd4661670b9e16d9c74da43e0389ef7e62` | GPL wireless stack (`cfg80211`, `mac80211`, `rtw88`, GPL headers) |
| `freewificam` | `https://github.com/KevinACoder/freewificam.git` | `linux-dev` | `57a7fb1307bba0c9b54279d915a348ea9274c009` | BSD LinuxKPI compatibility layer and its GPL used-surface overlay |
| `linux-firmware` | fetched files from `git.kernel.org` | n/a | sha256 in `manifests/firmware.sha256` | `rtw8822b_fw.bin` and `rtw8821c_fw.bin`; no git clone |

Notes:

- `dev` is the active branch for this repository and the BSP.  `master`/`main`
  in those two repositories is not the development line.
- The pins are **commits**, not branch heads.  The branch column is only a
  clone hint; the setup script always checks out the exact pin and verifies it.
- The fetched trees are not part of any git repository.  They land in the
  ignored `external/` directory and must not be committed.
- The historical workspace had this repository nested inside the BSP checkout
  as `cherryusb_rk3568/wifi-stack-rtos/`.  A standalone clone next to a
  sibling `cherryusb_rk3568/` is also supported; that is what the setup script
  creates.
- Firmware, the WPA2 lab passphrase and the toolchain are build inputs, not
  tracked sources.  See sections 3 and 5.

### Dependency graph

```text
rtos-wifi-stack  (Kconfig, ports/, apps/, tools/)
  |--- sibling BSP: cherryusb_rk3568  (platform/, boards, build gates)
  |       `--- CherryUSB             (upstream checkout + BSP patches)
  |--- linux                         (cfg80211 + mac80211 + rtw88 + GPL headers)
  |       `--- external/linux        (sparse checkout at the pin)
  |--- freewificam                   (BSD LinuxKPI + 18-header GPL overlay)
  |       `--- external/linuxkpi     (materialized by split-linuxkpi.sh)
  `--- linux-firmware                (two firmware blobs)
```

The stack is configured by `configs/<profile>.defconfig`.  A build first asks
the BSP for `libbsp.a` with a small handshake, then links the KPI, GPL and
application objects and checks the resulting image.  No board access is needed
to build.

## 2. Host requirements

Recommended: Ubuntu 22.04/24.04 or WSL2, x86_64.  The build is a GNU Make
build; CMake is not required.  On Debian/Ubuntu, the system packages are:

```sh
sudo apt-get update
sudo apt-get install -y git make build-essential python3 curl xz-utils ca-certificates
```

`tools/setup-dev.sh` checks for `git`, `make`, `python3`, `gcc`, `gzip`, `tar`,
`curl`, `xz` and `sha256sum`.  If something is missing it prints this exact
install line; `--install-deps` lets it run the `apt-get` line for you when
sudo is available.  If the repositories are private, also configure a GitHub
credential helper (HTTPS) or an SSH key and pass `--ssh`.

### Cross compiler

The build needs `aarch64-none-elf-gcc` (with `ar`, `ld`, `nm`, `objcopy`,
`readelf`).  The script uses, in order:

1. `aarch64-none-elf-gcc` already on `PATH`;
2. `$AARCH64_CROSS_PATH/bin/aarch64-none-elf-gcc` when `AARCH64_CROSS_PATH` is
   set;
3. a local archive passed with `--toolchain-archive FILE`; or
4. the pinned xPack GNU AArch64 Embedded GCC **13.2.1-1.1** release, downloaded
   into `<workspace>/toolchain/` and verified against sha256
   `bda035138579b596d7b0ca8815c06d11df24e063bd12c2a5c410f5ad61ec67a4`.

`--no-toolchain` disables step 4 and fails if no compiler is found.  The
image fingerprint records the compiler version; use the same toolchain when
comparing image bytes or publishing a reproducible build.

## 3. One-command setup

From a clone of this repository:

```sh
./tools/setup-dev.sh
```

What it does, in order:

1. checks host tools (and installs the apt line only with `--install-deps`);
2. clones `cherryusb_rk3568` as a sibling of this checkout if it is missing,
   on branch `dev` (or uses `--bsp-dir` / an existing `BSP`);
3. clones the `linux`, `freewificam` and `CherryUSB` references under
   `<workspace>/reference/` if they are missing, or reuses an existing
   checkout at the pinned commit; fetches a missing pin by commit when the
   remote allows it;
4. installs the cross compiler when needed (section 2);
5. materializes `cherryusb/` in the BSP with the recorded BSP patch series;
6. runs the three fetch/materialize scripts:
   - `tools/fetch-linux.sh --from <reference/linux-upstream>`
   - `tools/fetch-linuxkpi.sh --from <reference/freewificam>`
   - `tools/fetch-firmware.sh`
7. installs `--sta-psk-file` (if given) as `build/sta_psk` with mode 0600;
8. runs `./make.rtos check-static` and `./make.rtos check PROFILE=<profile>`,
   which builds and gates the image.

The default workspace is the parent of this checkout:

```text
<workspace>/
  rtos-wifi-stack/                 this repository (git, branch dev)
  cherryusb_rk3568/                BSP repository (git, branch dev)
    cherryusb/                     materialized upstream + BSP patches
  reference/
    linux-upstream/                pinned Linux reference (git)
    freewificam/                   pinned freewificam reference (git)
    CherryUSB/                     pinned CherryUSB reference (git)
  toolchain/                       only if the script downloaded the compiler
```

The script is idempotent for a normal rerun: existing checkouts are checked
at the pins and the fetch/materialize steps are safe to repeat.  A BSP
`cherryusb/` tree left by an older patch series is reported as stale; rerun
with `--force` to remove and re-materialize it.

### Common options

```sh
./tools/setup-dev.sh --help
./tools/setup-dev.sh --ssh
./tools/setup-dev.sh --profile rk3568-8822bu-scan --no-build
./tools/setup-dev.sh --sta-psk-file ~/.lab-psk \
    --profile rk3568-8822bu-tput
./tools/setup-dev.sh --reference-dir /path/to/refs \
    --firmware-dir /path/to/fw
```

| Option | Meaning |
|---|---|
| `--workdir DIR` | use `DIR` as the workspace root instead of this checkout's parent |
| `--bsp-dir DIR` | use `DIR` as the BSP checkout instead of `<workspace>/cherryusb_rk3568` |
| `--branch NAME` | BSP branch to clone (default `dev`) |
| `--profile NAME` | profile to build and check (default `rk3568-8822bu-scan`) |
| `--sta-psk-file FILE` | install the WPA2 passphrase as `build/sta_psk` (0600) |
| `--firmware-dir DIR` | copy the two firmware blobs from `DIR` instead of downloading |
| `--reference-dir DIR` | reuse existing `linux-upstream`, `freewificam`, `CherryUSB` checkouts under `DIR` |
| `--toolchain-archive FILE` | install the pinned xPack archive from a local file |
| `--no-toolchain` | do not download a compiler; require one on `PATH`/`AARCH64_CROSS_PATH` |
| `--no-build` | fetch and verify, stop before building |
| `--install-deps` | run the apt-get install line when a system tool is missing |
| `--ssh` | use `git@github.com:KevinACoder/...` clone URLs for private repositories |
| `--force` | replace a stale BSP `cherryusb/` materialization |

`BSP_URL`, `LINUX_URL`, `FREEWIFICAM_URL`, `CHERRYUSB_URL` and the branch/pin
variables can also be overridden from the environment.  HTTPS clone failures
are reported immediately; set `GIT_TERMINAL_PROMPT=1` if you want git's
interactive credential prompt instead.

## 4. Manual equivalent

The script is a wrapper around the repository's normal fetch tools.  For a
manual setup, from this checkout:

```sh
# 1. BSP (dev branch); put it next to this checkout
git clone --branch dev https://github.com/KevinACoder/cherryusb_rk3568.git \
  ../cherryusb_rk3568

# 2. Reference trees at the pins (or use --reference-dir later)
git clone --filter=blob:none --depth 1 --no-checkout --branch v7.3-rc2 \
  --single-branch https://github.com/KevinACoder/linux.git reference/linux-upstream
git -C reference/linux-upstream sparse-checkout init --cone
git -C reference/linux-upstream sparse-checkout set \
  net/wireless net/mac80211 drivers/net/wireless/realtek/rtw88 \
  include lib crypto arch/arm64/include arch/arm64/tools
git -C reference/linux-upstream checkout --detach \
  b98a1dfd4661670b9e16d9c74da43e0389ef7e62

git clone --depth 1 --branch linux-dev --single-branch \
  https://github.com/KevinACoder/freewificam.git reference/freewificam
git -C reference/freewificam checkout --detach \
  57a7fb1307bba0c9b54279d915a348ea9274c009

git clone --depth 1 --branch master --single-branch \
  https://github.com/KevinACoder/CherryUSB.git reference/CherryUSB
git -C reference/CherryUSB checkout --detach \
  8de1d6a62735cb9e830162a7a019993a3602a6d1

# 3. Materialize the build inputs
../cherryusb_rk3568/tools/fetch_cherryusb.sh \
  --from reference/CherryUSB
tools/fetch-linux.sh --from reference/linux-upstream
tools/fetch-linuxkpi.sh --from reference/freewificam
tools/fetch-linuxkpi.sh --check --from reference/freewificam
tools/apply-linuxkpi-patches.sh
tools/fetch-firmware.sh

# 4. Verify every pin and the licence boundary
../cherryusb_rk3568/tools/fetch_cherryusb.sh --check
tools/fetch-linux.sh --check
tools/apply-linuxkpi-patches.sh --check --from reference/freewificam
tools/fetch-firmware.sh --check

# 5. Build and gate one profile
./make.rtos check PROFILE=rk3568-8822bu-scan
```

When the BSP is next to this checkout, the build finds it automatically; a BSP
elsewhere can be selected with `BSP=/path/to/cherryusb_rk3568`.  Running the
script is preferred for a first installation because it also installs the
pinned compiler and checks the tool versions.

## 5. Profiles and the WPA2 passphrase

The default setup builds `rk3568-8822bu-scan`, which needs no passphrase:
firmware, efuse/MAC, chip init and a scan image.  The delivery station,
throughput and WPA2-AP profiles consume the lab AP's WPA2 passphrase as a
build input.  The passphrase is never tracked and never passed on a build
command line:

```sh
install -m 0600 /dev/null build/sta_psk
printf '%s' 'replace-with-the-lab-passphrase' > build/sta_psk
./make.rtos check PROFILE=rk3568-8822bu-tput
```

Or let the setup script install it (the source file is copied, then hidden in
the ignored `build/` directory):

```sh
./tools/setup-dev.sh --sta-psk-file ~/.lab-psk \
  --profile rk3568-8822bu-tput
```

The build fails early with `missing STA_PSK_FILE` if a profile needs it.  See
`./make.rtos list` and [`docs/PROFILE-MAP.md`](docs/PROFILE-MAP.md) for the
profile tiers; `rk3568-8822bu-scan` is a first-class no-passphrase smoke image.

## 6. Build and verify

```sh
./make.rtos check-static                  # no external trees, no compiler
./make.rtos check PROFILE=rk3568-8822bu-scan
./make.rtos check PROFILE=rk3568-8822bu-tput   # after build/sta_psk exists
```

`check` runs the in-repo gates (licence, closure, host tests, configuration,
no-`-D` rule), builds the image, and checks the image gates.  A successful run
prints `make.rtos: check PASS` and leaves:

- `build/rtos.bin` - flat raw image for the board, plus
  `build/image-manifest.json`;
- `build/rtos.elf` and `.map` - debug artefacts;
- the image fingerprint as the first console line when booted.

The bench and board-specific transfer/boot steps are outside this repository;
the image format and the bench-side procedure are described in
[`docs/BUILD.md`](docs/BUILD.md).  A build does not require the board, TFTP
server or access point.

## 7. Access and publishing checklist

The default URLs point at the `KevinACoder` repositories.  The setup script
fails with an explicit message in two cases:

- **Repository access** (`could not read Username`): the repository is private
  or credentials are missing.  Configure a GitHub SSH key and pass `--ssh`, or
  configure an HTTPS credential helper.
- **Unreachable pin** (`pin ... is not reachable`): the commit exists locally
  but the remote branch does not contain it yet.  A maintainer must push the
  branch/pin before others can run the one-command setup:

  ```sh
  git -C cherryusb_rk3568       push origin dev
  git -C rtos-wifi-stack        push origin dev
  git -C linux-upstream         push <remote> v7.3-rc2       # b98a1dfd...
  git -C freewificam            push github linux-dev        # 57a7fb13...
  # CherryUSB master at 8de1d6a6 is the public upstream pin
  ```

  The setup script verifies the exact commits, so simply pushing a moved
  branch head is not enough; the pinned commit must be reachable in the
  branch's history.

## 8. Troubleshooting

| Symptom | Fix |
|---|---|
| `missing tools: ...` | install the apt line in section 2, or rerun with `--install-deps` |
| `could not read Username for 'https://github.com'` | private repository or no credentials; configure SSH and use `--ssh`, or configure a credential helper |
| `pin ... is not reachable` | maintainer has not pushed the branch/pin; see section 7 |
| `aarch64-none-elf-gcc is still not on PATH` | install the toolchain, add `$AARCH64_CROSS_PATH/bin` to `PATH`, or pass `--toolchain-archive` |
| `missing STA_PSK_FILE` | create `build/sta_psk` or use `--sta-psk-file FILE` |
| `cherryusb/ is stale or dirty` | rerun the setup script with `--force` |
| `external/linux is not materialized` | run the setup script again (or the manual fetch in section 4) |
| `no configs/<name>.defconfig` | run `./make.rtos list`; check the profile name |
| build gate fails after changing a pin/config | run `./make.rtos check-static`, then the single `check` for that profile; do not bypass with `-D` flags |

The source-of-truth pins are also recorded in
[`docs/PINS.md`](docs/PINS.md), and the normal fetch behaviour is documented
in [`docs/BUILD.md`](docs/BUILD.md).  If the script and a pin disagree, the
pin and `manifests/` are authoritative; report the mismatch rather than
editing the manifest by hand.
