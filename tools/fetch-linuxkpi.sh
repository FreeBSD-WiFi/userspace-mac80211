#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Materialize or verify the BSD-only LinuxKPI compatibility tree.
# Thin wrapper; the rules and the manifest live in tools/split-linuxkpi.sh.
set -eu
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "$SELF_DIR/split-linuxkpi.sh" "$@"
