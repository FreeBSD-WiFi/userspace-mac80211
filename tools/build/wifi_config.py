# SPDX-License-Identifier: BSD-3-Clause
"""The generated-header contract shared by the generator and its checkers.

`kconfig-gen.py` renders `config.h`; the sources still consume the pre-Kconfig
macro names.  This module owns the one table that maps a Kconfig symbol to the
legacy name and says whether the name is a *value* (always defined, 0/1 or a
number) or a *presence* macro (defined only when the feature is on, because the
consumer tests it with #ifdef/#ifndef).

The distinction is load-bearing, not cosmetic:
  * `CONFIG_USBHOST_LIBUSB` is consumed with #ifndef in the BSP usb_config.h;
    defining it to 0 would make the header believe the libusb adapter is on.
  * `CONFIG_LKPI_SKBQ_DIAG` is consumed with #ifdef in the extracted LinuxKPI
    tree; 0 would enable it.
So presence macros are emitted only when their symbol is true, and
`check-config-coverage.py` fails if a source starts consuming a value macro
with #ifdef/#ifndef (or a presence macro that the table does not know).
"""

from __future__ import annotations

# (legacy name, Kconfig symbol, rendering mode)
#   "bool"  -> 1 / 0
#   "int"   -> the integer value
#   "u"     -> integer + "u"     (WIFI_CPU_HZ was -D...=$(x)u)
#   "U"     -> integer + "U"     (LKPI_USB_TD_ALIGN was -D...=$(x)U)
VALUE_ALIASES = [
    ("WIFI_BACKEND_CHERRYUSB", "BACKEND_CHERRYUSB", "bool"),
    ("WIFI_CPU_HZ", "CPU_HZ", "u"),
    ("WIFI_USBPOLL", "USB_COMPLETION_POLL", "bool"),
    ("WIFI_USBRECOVER", "USB_RECEIVE_RECOVERY", "bool"),
    ("WIFI_USBINFLIGHT", "USB_EP_DEPTH", "int"),
    ("LKPI_USB_EP_DEPTH", "USB_EP_DEPTH", "int"),
    ("LKPI_USB_TD_ALIGN", "STAGING_ALIGN", "U"),
    ("CONFIG_LKPI_SKB_POOL_NUM", "SKB_POOL_NUM", "int"),
    ("CONFIG_LKPI_SKB_DATA_POOL_NUM", "SKB_DATA_POOL_NUM", "int"),
    ("CONFIG_LKPI_SKB_HEAP_HDR_MAX", "SKB_HEAP_HDR_MAX", "int"),
    ("LWIP_TCP_WND", "LWIP_TCP_WND", "int"),
    ("LWIP_TCP_SND_BUF", "LWIP_TCP_SND_BUF", "int"),
    ("LWIPERF_CLIENT_DURATION_S", "LWIPERF_CLIENT_DURATION_S", "int"),
    ("WIFI_TPUT_SOAK", "CASE_TPUT_SOAK", "bool"),
    ("WIFI_TPUT_LADDER", "CASE_TPUT_RATE_LADDER", "bool"),
    ("WIFI_PINGSOAK", "CASE_PING_SOAK", "int"),
    ("WIFI_PING_GAP_MS", "CASE_PING_GAP_MS", "int"),
    ("WIFI_MON", "CASE_OBSERVER_TASK", "bool"),
    ("WIFI_BA", "STATION_BA", "bool"),
    ("WIFI_BITE", "BSP_USB_BITE", "bool"),
    ("WIFI_AIR", "DIAG_AIR_CENSUS", "bool"),
    ("WIFI_STAD", "DIAG_STAD", "bool"),
    ("WIFI_TCPOBS", "DIAG_TCP_OBSERVER", "bool"),
    ("WIFI_KEEPALIVE", "WIFI_KEEPALIVE", "bool"),
    ("WIFI_SDIO_PUMP_PRIO", "SDIO_PUMP_PRIO", "int"),
    ("WIFI_SDIO_PUMP_IRQ", "SDIO_PUMP_IRQ", "bool"),
    ("WIFI_FREEZE", "DIAG_FREEZE_PROBE", "bool"),
    ("WIFI_GEOCHK", "DIAG_GEO_CHECK", "bool"),
    ("WIFI_SKBHOLD", "DIAG_SKB_HOLDER", "bool"),
    ("WIFI_STALLSNAP", "DIAG_STALL_SNAPSHOT", "bool"),
    ("WIFI_USB_DRAIN_BAND", "USB_DRAIN_BAND", "int"),
]

# (legacy name, Kconfig symbol, "bool") -- emitted only when the symbol is y.
PRESENCE_ALIASES = [
    ("WIFI_USBRECOVER_LATE", "USB_RECEIVE_RECOVERY_LATE", "bool"),
    ("WIFI_URBLEDGER", "DIAG_URB_LEDGER", "bool"),
    ("WIFI_URBPROBE", "DIAG_URB_PROBE", "bool"),
    ("WIFI_STOPPROBE", "DIAG_STOP_PROBE", "bool"),
    ("WIFI_FATAL_WITNESS", "DIAG_FATAL_HOOK", "bool"),
    ("WIFI_SEAM", "DIAG_SEAM_CENSUS", "bool"),
    ("WIFI_SCHEDOBS", "DIAG_SCHED_OBSERVER", "bool"),
    ("WIFI_STAB", "DIAG_STABILITY_WITNESS", "bool"),
    ("CONFIG_LKPI_SKBQ_DIAG", "DIAG_SKB_QUEUE_OWNER", "bool"),
    ("CONFIG_LKPI_TXQ_AUDIT", "DIAG_TX_AUDIT", "bool"),
    ("CONFIG_LKPI_USB_OBS", "DIAG_USB_OBSERVER", "bool"),
    ("CONFIG_USBHOST_LIBUSB", "BACKEND_LIBUSB", "bool"),
    ("CONFIG_USBHOST_NO_LIBUSB", "BACKEND_CHERRYUSB", "bool"),
]

# (legacy name, Kconfig symbol, mode, gating symbol) -- defined only while the
# gating symbol is y (the direct backend's transfer geometry is meaningless on
# the libusb backend, and the old build only passed it there).
CHERRYUSB_ALIASES = [
    ("CONFIG_LKPI_USB_CHERRYUSB_STAGE_SIZE", "CHERRYUSB_STAGE_SIZE", "int",
     "BACKEND_CHERRYUSB"),
    ("CONFIG_LKPI_USB_CHERRYUSB_STAGE_SLOTS", "CHERRYUSB_STAGE_SLOTS", "int",
     "BACKEND_CHERRYUSB"),
    ("CONFIG_LKPI_USB_CHERRYUSB_SLOTS", "CHERRYUSB_TRANSFER_SLOTS", "int",
     "BACKEND_CHERRYUSB"),
]

# Names that only make sense as presence macros; the coverage checker uses this
# set to reject a value-style emission for them.
PRESENCE_ONLY = {name for name, _sym, _mode in PRESENCE_ALIASES}
PRESENCE_ONLY |= {name for name, _sym, _mode, _gate in CHERRYUSB_ALIASES}

# Names emitted as values; the coverage checker rejects an #ifdef/#ifndef
# consumer for these.
VALUE_ONLY = {name for name, _sym, _mode in VALUE_ALIASES}


def alias_value(kconf, symbol: str, mode: str, kc) -> str:
    """Render one alias value from the loaded Kconfig."""
    sym = kconf.syms.get(symbol)
    if sym is None:
        raise KeyError(f"alias target symbol {symbol} is missing from Kconfig")
    text = sym.str_value
    if mode == "bool":
        return "1" if text == "y" else "0"
    if mode in ("u", "U"):
        return f"{text or '0'}{mode}"
    if text == "":
        return "0"
    return text


def presence_on(kconf, symbol: str) -> bool:
    sym = kconf.syms.get(symbol)
    if sym is None:
        raise KeyError(f"presence symbol {symbol} is missing from Kconfig")
    return sym.str_value == "y"
