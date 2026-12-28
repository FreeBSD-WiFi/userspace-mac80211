# SPDX-License-Identifier: BSD-3-Clause
"""The generated-header contract for the host-only build.

`kconfig-gen.py` renders `config.h`.  The sources consume a few legacy macro
names; this module owns the one table from a Kconfig symbol to that name.
Both targets are integer symbols, so the alias is always defined with the
symbol's value.
"""

from __future__ import annotations

# (legacy name, Kconfig symbol, rendering mode)
#   "int" -> the integer value
#   "U"   -> integer + "U"
VALUE_ALIASES = [
    ("LKPI_USB_EP_DEPTH", "USB_EP_DEPTH", "int"),
    ("CONFIG_LKPI_SKB_POOL_NUM", "SKB_POOL_NUM", "int"),
    ("CONFIG_LKPI_SKB_DATA_POOL_NUM", "SKB_DATA_POOL_NUM", "int"),
    ("CONFIG_LKPI_SKB_HEAP_HDR_MAX", "SKB_HEAP_HDR_MAX", "int"),
]


def alias_value(kconf, symbol: str, mode: str, kc) -> str:
    """Render one alias value from the loaded Kconfig."""
    sym = kconf.syms.get(symbol)
    if sym is None:
        raise KeyError(f"alias target symbol {symbol} is missing from Kconfig")
    text = sym.str_value
    if mode in ("U", "u"):
        return f"{text or '0'}{mode}"
    if text == "":
        return "0"
    return text
