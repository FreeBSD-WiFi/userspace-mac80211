# GPL used-surface headers

This directory carries the 18 GPL-2.0 (or GPL-2.0-or-later) used-surface
headers that the in-tree BSD LinuxKPI compatibility layer needs.  They are
trimmed copies of Linux headers and are distributed under the GPL; the
licence text is in [`COPYING`](COPYING).  They are **not** BSD-3-Clause.

The headers may be changed only to keep them in sync with
[`../linuxkpi/`](../linuxkpi/README.md) and the imported tree in
[`../linux-wireless/`](../linux-wireless/README.md); see
`docs/LICENSE-BOUNDARY.md` and `LICENSES.md` in the repository root.
