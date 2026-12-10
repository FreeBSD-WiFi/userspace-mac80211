#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Final wifi image: BSP lib first (Apache-2.0, no GPL), then the stack's KPI +
# GPL objects and the app. ADR-0003/0005: the GPL image is linked here, never
# by the BSP.
set -eu
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SELF_DIR/.." && pwd)"
BSP="${BSP:-$ROOT/..}"
PROFILE="${PROFILE:-rk3568-itx-wifi-bsp}"

make -C "$BSP" PROFILE="$PROFILE" lib
make -C "$ROOT" image
printf 'image: %s (%s bytes)\n' "$ROOT/build/rtos.bin" \
	"$(stat -c '%s' "$ROOT/build/rtos.bin")"
PROFILE="$PROFILE" "$ROOT/tools/check-image.sh"
