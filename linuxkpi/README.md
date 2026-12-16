# BSD LinuxKPI compatibility layer

This tree is maintained in this repository.  It is the portable BSD-3-Clause
(per-file SPDX: BSD-3-Clause, Apache-2.0 or MIT) Linux kernel API face that the
imported `cfg80211`/`mac80211` and `rtw88` sources compile against.

The initial import came from the `components/liblinux80211` face of the
freewificam reference at `57a7fb1307bba0c9b54279d915a348ea9274c009`; the
downstream changes previously recorded under `patches/linuxkpi/` are folded
into this tree.  There is no build-time dependency on freewificam.

The GPL-2.0 used-surface headers that the compatibility layer needs are in
[`../linuxkpi-gpl/`](../linuxkpi-gpl/README.md).  The GPL wireless stack, the
`rtw88` driver and the other headers it uses are tracked in
[`../linux-wireless/`](../linux-wireless/README.md); no Linux source tree is
needed at build time.
