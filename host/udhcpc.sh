#!/bin/sh
# SPDX-License-Identifier: BSD-3-Clause
#
# BusyBox udhcpc hook for configuring the host TAP interface.  It sets the
# IPv4 address and default route but deliberately leaves /etc/resolv.conf
# alone, so it is safe to use inside a throwaway network namespace.
#
#   busybox udhcpc -i uwifi0 -n -q -s host/udhcpc.sh

case "$1" in
deconfig)
	ip addr flush dev "$interface" 2>/dev/null || true
	ip link set "$interface" up 2>/dev/null || true
	;;
bound|renew)
	ip link set "$interface" up 2>/dev/null || true
	ip addr replace "$ip/$mask" dev "$interface" || exit 1
	if [ -n "${router:-}" ]; then
		set -- $router
		ip route replace default via "$1" dev "$interface" || exit 1
	fi
	;;
esac
exit 0
