# Filtering the Linux wireless sources

This runbook extracts the two host-project history repositories from a Linux
kernel mirror:

| Repository | Linux source paths | Layout |
|---|---|---|
| `linux-wireless` | `net/mac80211/`, `net/wireless/`, the 76-header closure, and the three lib helpers | Original Linux paths, without `drivers/` |
| `linux-wireless-drivers` | `drivers/net/wireless/realtek/rtw88/` | Paths relative to `drivers/`, so the repository can be mounted at `linux-wireless/drivers` |

The history of the selected paths is preserved, with upstream commit metadata,
and the path layout is not changed except for stripping the `drivers/` prefix
from the driver repository. The procedure does not run clang-format.

The default reference pin is Linux `v7.3-rc2`, tag commit
`df2908090cda368b01ff43709f51890076c56157`. Change `TAG` and `EXPECTED` to use
another pin.

## Prerequisites

- `git` with partial-clone (`--filter=blob:none`) support; if the mirror does
  not support partial clones, clone normally and skip the blob-fetch step.
- `git-filter-repo`. The examples below call a standalone script; replace the
  function body with `git filter-repo "$@"` if it is installed as a git
  subcommand.
- The current host-project header manifest:
  [`manifests/linux-wireless-headers.txt`](../manifests/linux-wireless-headers.txt).
- Enough scratch space for a partial Linux clone and the temporary filtered
  tree, plus the two small output repositories.

## 1. Prepare the path lists

Use absolute paths in the variables and adjust them to the checkout. The
examples use the working directories of this workspace.
Run the command blocks in order in the same shell so the variables and the
`filter_repo` function remain defined.

```sh
SUPER=/storage/home/virusv/userspace_wifi/rtos-wifi-stack
OUT=/storage/home/virusv/userspace_wifi
WORK=/tmp/linux-wireless-filter
LINUX_URL=git@git.home.lan:mirrors/linux.git
TAG=v7.3-rc2
EXPECTED=df2908090cda368b01ff43709f51890076c56157

filter_repo() {
  python3 /tmp/git-filter-repo "$@"
}

rm -rf "$WORK"
mkdir -p "$WORK"
cd "$WORK"

# Core paths: the two source directories, the three lib helpers and the
# current 76-header closure.  Drivers are deliberately absent.
{
  printf '%s\n' 'net/mac80211/' 'net/wireless/'
  printf '%s\n' \
    'lib/math/reciprocal_div.c' \
    'lib/crypto/aes.c' \
    'lib/crypto/fips-aes.h'
  grep -v '^#' "$SUPER/manifests/linux-wireless-headers.txt"
} | sort -u > core-paths.txt

# Driver paths are kept relative to Linux drivers/.
printf '%s\n' 'drivers/net/wireless/realtek/rtw88/' > drivers-paths.txt

# The combined set is used for one expensive history rewrite; it is split
# into the two repositories in step 5.
cat core-paths.txt drivers-paths.txt | sort -u > combined-paths.txt
```

The header list is the v7.3-rc2 closure. If a new kernel pin requires new
headers, recompute the closure from the compile dependency files and update
[`manifests/linux-wireless-headers.txt`](../manifests/linux-wireless-headers.txt)
before running this procedure.

## 2. Clone the Linux mirror at the pin

```sh
cd "$WORK"
git clone --filter=blob:none --no-checkout --no-tags \
  --single-branch --branch "$TAG" "$LINUX_URL" linux
cd linux
test "$(git rev-parse "$TAG^{}")" = "$EXPECTED"
git switch -c main HEAD
git tag -d "$TAG" >/dev/null
```

The warning that the picked ref is not a commit is expected for an annotated
tag; the `rev-parse "$TAG^{}"` check above validates the commit. Deleting the
scratch tag leaves only `main` for the history rewrite; the output
repositories get their own annotated tags in step 5.

## 3. Fetch only the blobs used by the tracked paths

The source clone is a partial clone. `git filter-repo` exports with
`--no-data` and reuses blob objects, so the blobs that belong to the selected
paths must exist locally before the rewrite, or fast-import fails with a
missing blob.

```sh
git log --raw --no-abbrev --full-history --no-renames -m --format='' \
  HEAD -- $(cat ../combined-paths.txt) \
  | awk '/^:/{print $3; print $4}' \
  | grep -v '^0*$' | sort -u > ../blobs.txt

git -c fetch.negotiationAlgorithm=noop fetch origin \
  --no-tags --no-write-fetch-head --recurse-submodules=no \
  --filter=blob:none --stdin < ../blobs.txt
```

The path-limited `git log` walks the full Linux history and can take a long
time when all paths are passed in one invocation. It can be parallelized by
path group; this is optional:

```sh
mkdir -p "$WORK/scan"
awk -v n=8 -v out="$WORK/scan" \
  '{print > (out "/p" (NR % n))}' "$WORK/combined-paths.txt"

pids=""
for g in "$WORK"/scan/p*; do
  (
    git log --raw --no-abbrev --full-history --no-renames -m --format='' \
      HEAD -- $(cat "$g") \
      | awk '/^:/{print $3; print $4}' \
      | grep -v '^0*$' > "$g.blobs"
  ) &
  pids="$pids $!"
done
for p in $pids; do wait "$p"; done
cat "$WORK"/scan/*.blobs | sort -u > "$WORK/blobs.txt"

git -c fetch.negotiationAlgorithm=noop fetch origin \
  --no-tags --no-write-fetch-head --recurse-submodules=no \
  --filter=blob:none --stdin < "$WORK/blobs.txt"
```

## 4. Rewrite the combined tracked-path history

This keeps the two sets together for a single history rewrite. Keeping the
paths unchanged lets the later split reuse the same commits.

```sh
cd "$WORK/linux"
filter_repo --paths-from-file ../combined-paths.txt --force
```

Make one clean, small clone of the rewritten repository. The clone copies
only objects reachable from `main`; the original filtered working repository
still contains the large promisor pack from the partial clone.

```sh
cd "$WORK"
git clone --no-local --no-tags --single-branch --branch main linux combined
```

## 5. Split into the two repositories

```sh
cd "$WORK"
git clone --no-local --no-tags --single-branch --branch main combined core
git clone --no-local --no-tags --single-branch --branch main combined drivers
for r in core drivers; do
  git -C "$r" remote remove origin
done

# Core: remove the drivers path from all history.
cd "$WORK/core"
filter_repo --invert-paths --path drivers/ --force
git tag -a v7.3-rc2 -m \
  "Filtered Linux wireless history for the host project; source v7.3-rc2 commit df2908090cda368b01ff43709f51890076c56157."

# Driver: treat drivers/ as the repository root.  The resulting paths start
# at net/wireless/realtek/rtw88/, so the repository maps to linux-wireless/drivers.
cd "$WORK/drivers"
filter_repo --subdirectory-filter drivers/ --force
git tag -a v7.3-rc2 -m \
  "Filtered Linux rtw88 history for the host project; source v7.3-rc2 commit df2908090cda368b01ff43709f51890076c56157."
```

Create the tags before adding any host-local commit below. That keeps
`v7.3-rc2` on the pure filtered upstream tree; local adaptation is committed
afterwards. Filtered commit hashes differ from Linux commit hashes; the tag
messages and the source commit above are the provenance record.

## 6. Add the host-local driver and documentation commits

The driver repository carries the rtw88 host-port delta recorded in
[`docs/PATCH-POLICY.md`](PATCH-POLICY.md) and the current
`linux-wireless-drivers` history.  Linux's root `COPYING` is not part of the
filtered path set and is not added to either repository.

For the driver repository, apply the recorded rtw88 host-port delta as a
separate commit. The current delta is the
`RTW_USB_MAX_XMITBUF_SZ` change in `net/wireless/realtek/rtw88/usb.h`; it
must not be combined with the upstream history. The resulting change is
visible with:

```sh
cd "$WORK/drivers"
git diff v7.3-rc2 -- net/wireless/realtek/rtw88/usb.h
```

Then stage the file and commit it with the project's recorded delta message,
for example:

```sh
git add net/wireless/realtek/rtw88/usb.h
git commit -m "wifi: rtw88: raise USB TX buffer for host port" \
  -m "Recorded host-port delta from the Linux v7.3-rc2 import."
```

Do not run clang-format on either repository. The imported source formatting
must remain the Linux formatting.

The core repository also carries the host-project README as a local commit
after the filtered history.  It is not Linux content:

```sh
cp "$SUPER/linux-wireless/README.md" "$WORK/core/README.md"
git -C "$WORK/core" add README.md
git -C "$WORK/core" commit -m "docs: describe the split wireless repositories" \
  -m "Describe the filtered core, the nested driver repository and the driver host-port delta."
```

## 7. Verify and publish

Expected contents at the tags:

| Repository | `v7.3-rc2` files | `main` files |
|---|---:|---:|
| `linux-wireless` | 220 | 221 (adds the host README) |
| `linux-wireless-drivers` | 98 | 98 (local usb.h delta) |

```sh
test "$(git -C "$WORK/core" ls-tree -r --name-only v7.3-rc2 | wc -l)" -eq 220
test "$(git -C "$WORK/drivers" ls-tree -r --name-only v7.3-rc2 | wc -l)" -eq 98
test ! -e "$WORK/core/drivers"
git -C "$WORK/core" status --short
git -C "$WORK/drivers" status --short
git -C "$WORK/core" log --oneline --decorate -3
git -C "$WORK/drivers" log --oneline --decorate -3
```

Move the two repositories to their final output paths after verifying them:

```sh
mv "$WORK/core" "$OUT/linux-wireless"
mv "$WORK/drivers" "$OUT/linux-wireless-drivers"
```

Both repositories are standalone and have no remote. Add the intended remotes
and push them separately. In the current host-project layout, `linux-wireless`
is the core submodule and the driver repository is a nested submodule at
`linux-wireless/drivers` in that core repository, because the driver
repository root contains `net/wireless/realtek/rtw88/`.

Clean up the scratch tree only after the two repositories have been verified:

```sh
rm -rf "$WORK"
```
