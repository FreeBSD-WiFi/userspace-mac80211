# ports/hostap — provenance

This directory is the first-party platform bottom of the imported NXP
`wpa_supplicant-rtos` tree (`third-party/wpa_supplicant-rtos/`).  It is not a
copy of NXP code: it is the glue the reference line
`project_linux_wcam/freewificam` used at pin `57a7fb13` to run the imported
hostapd AP MLME and wpa_supplicant STA on this repository's LinuxKPI face,
ported to this repository's own seams.

| File | Origin | Change from the reference |
|---|---|---|
| `osa_lkpi.c` | `components/liblinux80211/hostap/osa_lkpi.c` @ 57a7fb13 | none |
| `netif_lkpi.c` | same | added `netifapi_netif_index_to_name()` because this repository's lwIP is a pruned build without the netifapi thread wrapper (the NXP entry calls it; the image has one wireless netif) |
| `driver_lkpi.c` | same | none |
| `hostap_ap.c` | same | none |
| `sta_wpa.c` | same | none |
| `l2_packet_lkpi.c` | same | none |
| `hostap_console.c` | new here | `printf_`/`vprintf_` for the hostap world; the reference bound these to its `third-party/printf` component, which this repository does not carry (it has its own locked console writer) |
| `include/fsl_os_abstraction.h`, `include/fsl_debug_console.h`, `include/wm_net.h` | same | none (NXP SDK header substitutes) |
| `include/hostap_config.h`, `include/hostap_config_sta.h` | same | added `LWIP_NETIF_API 1` so `lwip/netifapi.h` declares the one function the entry calls; the function is implemented in `netif_lkpi.c` |
| `include/hostap_printf_bind.h` | same | none |
| `include/hostap_symbols.h` | new here | renames hostap's `aes_encrypt`/`aes_decrypt`/`hmac_sha1` in the hostap compile world; this repository links Linux `lib/crypto/aes.c` for mac80211's AES-CMAC, so the names collide with different signatures |
| `../hostap_nl80211.c` | `components/liblinux80211/hostap_nl80211.c` @ 57a7fb13 | restored the reference's 8189FTV-only weak group-key fixup for the ADR-0015 rtl8189fs line (the weak reference is NULL in other images, so their key path is unchanged); the AP/STA nl80211 seam is otherwise unchanged |
| `../hostap_rx_wrap.c` | same | none |

The two `../hostap_*.c` files stay in the Linux/KPI world (`linuxkpi_core.h`,
`net/cfg80211.h`); the files in this directory carry hostap's headers and the
NXP OSA shims and are compiled in their own flag world (see the Makefile's
`HOSTAP_CFLAGS`).  The two worlds meet only through the plain-C headers in
`linuxkpi/include/linux80211/` (`hostap_ap.h`, `hostap_drv.h`,
`sta_drv.h`, `sta_wpa.h`) and `ports/netdev/lkpinetif_seam.h`.

The imported tree is unchanged except for
`third-party/wpa_supplicant-rtos/patches/`; the reference's own first-party
run numbers and comments were not carried over.
