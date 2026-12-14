#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# check-commit-msg.sh - enforce the commit convention of this repository.
#
#   tools/check-commit-msg.sh <message-file>
#   tools/check-commit-msg.sh -        # read the message from stdin
#
# Subject: <prefix>: <lowercase imperative ...>, at most 72 characters.
# Prefixes: wifi: code/build/config; docs: readme and doc pages; runs: a
# recorded round; skills: process documents; bsp: the sibling board repository.
# Merge and revert commits are exempt.
set -u

file="${1:--}"
if [ "$file" = "-" ]; then
	msg="$(cat)" || exit 2
else
	[ -f "$file" ] || { echo "check-commit-msg: no such file: $file" >&2; exit 2; }
	msg="$(cat "$file")" || exit 2
fi

subject="${msg%%$'\n'*}"
fail=0
say() { printf 'check-commit-msg: %s\n' "$*" >&2; }
bad() { say "FAIL: $*"; fail=1; }

case "$subject" in
	Merge*|Revert*) exit 0 ;;
esac

if [ -z "$subject" ]; then
	bad "empty subject"
	exit 1
fi

if ! [[ "$subject" =~ ^(wifi|docs|runs|skills|bsp):\ [a-z0-9] ]]; then
	bad "subject must start with one of 'wifi: ', 'docs: ', 'runs: ', 'skills: ', 'bsp: ' and a lowercase word"
fi
if [ "${#subject}" -gt 72 ]; then
	bad "subject is ${#subject} characters (limit 72)"
fi
if [[ "$subject" =~ \.$ ]]; then
	bad "subject must not end with a period"
fi
case "$msg" in
	*zhugengyu*|*zhugy*)
		bad "message names a retired author identity; commits are authored as kevinacoder" ;;
esac

if [ "$fail" = 0 ]; then
	exit 0
fi
say "see CONTRIBUTING.md (Commits) for the format"
exit 1
