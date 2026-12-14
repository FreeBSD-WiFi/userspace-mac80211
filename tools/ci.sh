#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# ci.sh - the two gate tiers of this repository.
#
#   tools/ci.sh static   no external trees, no cross toolchain: the public CI
#                        job and ./make.rtos check-static run exactly this
#   tools/ci.sh full     the lab gate: fetched trees, aarch64 toolchain, every
#                        first-class profile built from clean, image gates, the
#                        no-D dry run, the in-repo closure/host gate and the
#                        reproducibility check
#
# The board cases are not part of either tier: they need the bench and are run
# by the lab harness, with their evidence kept outside this repository.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
fail=0
say() { printf 'ci: %s\n' "$*"; }
die() { printf 'ci: FAIL: %s\n' "$*" >&2; exit 1; }

tier="${1:-}"
case "$tier" in
	static|full) ;;
	*) echo "ci: usage: tools/ci.sh static|full" >&2; exit 2 ;;
esac

say "tier=$tier"
say "check-static"
if ! make check-static >"${TMPDIR:-/tmp}/ci-static.log" 2>&1; then
	say "FAIL: check-static (log: ${TMPDIR:-/tmp}/ci-static.log)"
	exit 1
fi

if [ "$tier" = static ]; then
	say "static gates: PASS"
	exit 0
fi

say "external pins"
./tools/fetch-linux.sh --check || die "external/linux pin"
# The compatibility-layer tree carries this repository's recorded patch series,
# so the exact-pin check cannot apply to the patched files; the series checker
# verifies "pin + series" and reverses a copy to prove it.
./tools/apply-linuxkpi-patches.sh --check || die "linuxkpi pin + patch series"
./tools/fetch-firmware.sh --check || die "firmware pin"

say "in-repo gate (license, closure, host tests)"
make check >"${TMPDIR:-/tmp}/ci-check.log" 2>&1 || die "make check (log: ${TMPDIR:-/tmp}/ci-check.log)"
tail -6 "${TMPDIR:-/tmp}/ci-check.log"

say "no-D dry run (first-class profiles)"
./tools/check-no-d.sh --run || die "check-no-d --run"

matrix="$(awk -F'\t' '$2 == "first-class" {print $1}' configs/profiles.tsv)"
[ -n "$matrix" ] || die "no first-class profiles in configs/profiles.tsv"

say "image matrix: $(echo "$matrix" | tr '\n' ' ')"
for profile in $matrix; do
	build="$ROOT/build/ci/$profile"
	rm -rf "$build"
	say "build $profile"
	if ! BUILD="$build" ./tools/build-image.sh --profile "$profile" \
		>"${TMPDIR:-/tmp}/ci-build-$profile.log" 2>&1; then
		say "FAIL: build $profile (log: ${TMPDIR:-/tmp}/ci-build-$profile.log)"
		tail -20 "${TMPDIR:-/tmp}/ci-build-$profile.log" >&2
		fail=1
		continue
	fi
	sha256sum "$build/rtos.bin"
done

say "reproducibility (two clean builds of the delivery profile)"
rm -rf build/ci/repro-a build/ci/repro-b
BUILD=build/ci/repro-a ./tools/build-image.sh --profile rk3568-8822bu-tput \
	>/dev/null 2>&1 || die "repro build a"
BUILD=build/ci/repro-b ./tools/build-image.sh --profile rk3568-8822bu-tput \
	>/dev/null 2>&1 || die "repro build b"
a="$(sha256sum build/ci/repro-a/rtos.bin | cut -d' ' -f1)"
b="$(sha256sum build/ci/repro-b/rtos.bin | cut -d' ' -f1)"
if [ "$a" = "$b" ]; then
	say "reproducibility: PASS ($a)"
else
	say "FAIL: reproducibility $a != $b"
	fail=1
fi
rm -rf build/ci/repro-a build/ci/repro-b

[ "$fail" = 0 ] || die "one or more full-tier gates failed"
say "full gate: PASS"
