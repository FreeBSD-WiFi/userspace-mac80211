#!/bin/sh
# SPDX-License-Identifier: BSD-3-Clause
#
# Install this repository's git hooks locally.  The hooks run the same checkers
# CI runs; they are advisory (a hook can be skipped with --no-verify) and never
# touch the network.
#
#   tools/install-hooks.sh
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HOOKS="$ROOT/.git/hooks"
[ -d "$HOOKS" ] || { echo "install-hooks: $HOOKS is missing (not a git checkout?)" >&2; exit 1; }

cat > "$HOOKS/commit-msg" <<'EOF'
#!/bin/sh
# Installed by tools/install-hooks.sh
exec "$(git rev-parse --show-toplevel)/tools/check-commit-msg.sh" "$1"
EOF
chmod +x "$HOOKS/commit-msg"
echo "install-hooks: commit-msg hook installed in $HOOKS"
