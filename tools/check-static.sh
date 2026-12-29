#!/bin/sh
# SPDX-License-Identifier: BSD-3-Clause
#
# Static gates that need no radio, firmware or compiled host artifacts:
#   - GPL/BSD licence boundary
#   - Markdown link and repository-shell metadata checks
#   - vendor wpa_supplicant / hostapd repository verification
#   - public-language vocabulary check
#   - Kconfig tree and every host defconfig parse and render deterministically
#
# `make check-static` and `tools/ci.sh static` run exactly this.
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PYTHON="${PYTHON:-python3}"
cd "$ROOT"

"$ROOT/tools/check-license.sh"
"$PYTHON" "$ROOT/tools/check-doc-links.py"
"$ROOT/tools/check-repo-shell.sh"
"$ROOT/tools/check-wpa-supplicant.sh"
"$ROOT/tools/check-hostapd.sh"
"$PYTHON" "$ROOT/tools/build/check-public-language.py"
"$PYTHON" "$ROOT/tools/build/kconfig-gen.py" --validate

printf '%s\n' "check-static: PASS"
