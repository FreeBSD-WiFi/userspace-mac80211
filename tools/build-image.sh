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
# One image = one case + one arm, and both are named on the command line here
# so the run's commands.txt states exactly what was measured. APP is the case
# (wifi-join / wifi-tput / ...); POOL is the skb-pool arm (std / big), printed
# by the throughput case at boot.
APP="${APP:-wifi-probe}"
POOL="${POOL:-std}"

make -C "$BSP" PROFILE="$PROFILE" lib
make -C "$ROOT" APP="$APP" POOL="$POOL" image
printf 'image: %s (%s bytes) app=%s pool=%s\n' "$ROOT/build/rtos.bin" \
	"$(stat -c '%s' "$ROOT/build/rtos.bin")" "$APP" "$POOL"
PROFILE="$PROFILE" "$ROOT/tools/check-image.sh"
