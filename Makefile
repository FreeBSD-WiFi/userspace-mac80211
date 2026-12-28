# SPDX-License-Identifier: BSD-3-Clause
#
# Host-userspace build and test entry.
#
# The real Linux cfg80211 + mac80211 + rtw88 stack is built into two normal
# hosted programs:
#   wifi-host      station (upstream wpa_supplicant 2.12 + ports/wpa_lkpi)
#   wifi-host-ap   AP      (upstream hostapd 2.12 + ports/hostap)
#
# `make` builds both roles.  `make station` and `make ap` build one.
# `make check` runs the static gates, builds both roles and runs the host
# regression test.  `make fetch` retrieves the pinned rtw88 firmware blobs.
#
# GNU make is required.  On FreeBSD use gmake (the host Makefile uses GNU make
# features); on Linux the default make is GNU make.

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))

.PHONY: all station ap tests check check-static clean distclean fetch hooks setup

all:
	+$(MAKE) -C host

station:
	+$(MAKE) -C host station

ap:
	+$(MAKE) -C host ap

tests:
	+$(MAKE) -C tests/host/hostap-runtime

check-static:
	$(ROOT)/tools/check-static.sh

check: check-static
	+$(MAKE) -C host
	+$(MAKE) -C tests/host/hostap-runtime

clean:
	+$(MAKE) -C host clean
	rm -f $(ROOT)/build/hostap-runtime-test

distclean:
	rm -rf $(ROOT)/build

fetch:
	$(ROOT)/tools/fetch-firmware.sh

hooks:
	$(ROOT)/tools/install-hooks.sh

setup:
	$(ROOT)/tools/setup-dev.sh
