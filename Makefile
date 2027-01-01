# SPDX-License-Identifier: BSD-3-Clause
#
# Host-userspace build and test entry.
#
# The real Linux cfg80211 + mac80211 core is built into normal hosted programs
# and the driver sources are built as loadable shared objects:
#   wifi-host        station stack, TAP and Unix-socket link server
#   wpa_supplicant   standard upstream 2.12 station process (wpa_supplicant.conf,
#                    Unix ctrl_iface, event-driven lkpi wpa_driver_ops)
#   wpa_cli          standard upstream control client
#   wifi-host-ap     AP (upstream hostapd 2.12 + ports/hostap)
#
# `make` builds both roles.  `make station` and `make ap` build one.
# `make check` runs the static gates, builds both roles and runs the host
# regression tests.  `make fetch` retrieves the pinned rtw88 firmware blobs.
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
	+$(MAKE) -C tests/host/sta-link
	+$(MAKE) -C tests/host/wpa-standard
	+$(MAKE) -C tests/host/lkpi-timer

check-static:
	$(ROOT)/tools/check-static.sh

check: check-static
	+$(MAKE) -C host
	+$(MAKE) -C tests/host/hostap-runtime
	+$(MAKE) -C tests/host/sta-link
	+$(MAKE) -C tests/host/wpa-standard
	+$(MAKE) -C tests/host/lkpi-timer

clean:
	+$(MAKE) -C host clean
	rm -f $(ROOT)/build/hostap-runtime-test \
		$(ROOT)/build/sta-link-test-server \
		$(ROOT)/build/sta-link-test-client \
		$(ROOT)/build/wpa-standard-test-fake-host \
		$(ROOT)/build/wpa-standard-test-driver \
		$(ROOT)/build/lkpi-timer-test

distclean:
	rm -rf $(ROOT)/build

fetch:
	$(ROOT)/tools/fetch-firmware.sh

hooks:
	$(ROOT)/tools/install-hooks.sh

setup:
	$(ROOT)/tools/setup-dev.sh
