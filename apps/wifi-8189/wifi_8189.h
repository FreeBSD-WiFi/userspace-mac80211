/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    wifi_8189.h
 * @brief   The RTL8189FTV SDIO line's shared bring-up: card/driver attach,
 *          the real cfg80211/nl80211 open join, the NXP WPA2 station, the
 *          lwIP netif and the ping arms.
 *
 * The attach is the vendor stack's own order: LinuxKPI core, the BSP SDIO
 * backend install, the module_init walk (which registers the rtl8189fs SDIO
 * driver), then the SDIO engine's start (card enumeration -> driver probe ->
 * firmware -> wiphy/netdev).  The station layers only use the real
 * cfg80211/nl80211 path and the lwIP egress; the vendor driver owns its MLME.
 *
 * The app is compiled in the stack world and never includes hostap/lwIP
 * headers; the supplicant and netif faces are plain-C headers.
 */
#ifndef WIFI_8189_H
#define WIFI_8189_H

#include <stdint.h>

#include "lkpinetif_seam.h"

struct net_device;
struct wiphy;

/* The bench AP and the static station address used by every 8189 case. */
#define WIFI_8189_AP_SSID	"labwifi-ar-ht20s"
#define WIFI_8189_AP_FREQ_MHZ	2432u
#define WIFI_8189_BOARD_IP	"192.168.99.2"
#define WIFI_8189_BOARD_MASK	"255.255.255.0"
#define WIFI_8189_AP_IP		"192.168.99.1"
#define WIFI_8189_TCP_PORT	5001u

/*
 * The link the attach found.  `dev`/`wiphy` are driver-owned and stay valid
 * while the interface is registered; the MAC/BSSID are copies.
 */
struct wifi_8189_link {
	struct net_device	*dev;
	struct wiphy		*wiphy;
	unsigned char		 mac[6];
	unsigned char		 bssid[6];
	int			 freq_mhz;
};

/*
 * Attach: LinuxKPI core init, BSP SDIO backend install, module_init walk, SDIO
 * start, wait for the rtl8189fs wiphy/netdev ("wlan0"), open the interface and
 * report the bus counters.  `verbose` selects the driver's own log level
 * (attach evidence uses RTW_LOG_INFO; station/throughput boots use ERR so the
 * 115200 console does not tax the association).
 *
 * Returns 0 on success; prints a tagged FAIL line and returns a negative value
 * when the card, the driver probe, the netdev or the open fails.
 */
int	wifi_8189_attach(const char *tag, struct wifi_8189_link *link,
	    int verbose);

/* Attach variant for the AP case: the same probe/wait, but when `open` is 0
 * the interface is left down so the caller can switch it to AP before its
 * first dev_open(). */
int	wifi_8189_attach_ex(const char *tag, struct wifi_8189_link *link,
	    int verbose, int open);

/* Assemble the lwIP netif over wlan0 with the static bench address. */
int	wifi_8189_netif_up(const char *tag, struct wifi_8189_link *link);

/* AP role: 192.168.99.1/24, no gateway (the client is .2). */
int	wifi_8189_netif_up_ap(const char *tag, struct wifi_8189_link *link);

/* Scan the bench channel, find the bench SSID and join it as an open network
 * through the real nl80211 handler path.  Returns 0 once cfg80211 reports the
 * station connected; the selected BSSID/frequency land in `link`. */
int	wifi_8189_open_join(const char *tag, struct wifi_8189_link *link);

/* Run the NXP wpa_supplicant station (WPA2-PSK/CCMP).  The lwIP netif must be
 * up first: the imported supplicant entry resolves its interface through the
 * lwIP netif.  Returns 0 when the supplicant reaches WPA_COMPLETED. */
int	wifi_8189_wpa2_join(const char *tag, struct wifi_8189_link *link);

/* One ICMP echo arm at the AP; fills the report and prints the anchor. */
int	wifi_8189_ping(const char *tag, unsigned count, unsigned payload_len,
	    struct lkpinetif_ping_report *out);

/*
 * The AP->station witness window: print the start anchor, wait `ms`, then print
 * the board's own seam counters over the window.  The host pings the station
 * while the window is open; the counters are what a host 0/N is read against.
 */
void	wifi_8189_peer_window(const char *tag, unsigned ms);

/* One line of the adapter's own counters (seam + lwIP MIB). */
void	wifi_8189_diag(const char *tag);

/* Throughput case: six 30 s interleaved TCP windows after the WPA2 join. */
int	wifi_8189_tput_run(const char *tag, struct wifi_8189_link *link);

/* Throughput measurement scenario: request the profile's CPU OPP before radio
 * work and report the boot/requested/readback/measured clocks.  Returns 0 when
 * the request succeeded (or the profile asks for the boot OPP). */
int	wifi_8189_cpu_setup(void);

/* AP cases: bring the AP up, print the wifi-ap: anchors (A1/A2/A3) and, when
 * CONFIG_AP_STOP_AFTER_A3 is off, run the AP six-phase throughput table. */
int	wifi_8189_ap_run(const char *tag);

/* AP throughput phase table (ap_tput_8189.c). */
int	wifi_8189_ap_tput_run(const char *tag, struct wifi_8189_link *link);

#endif /* WIFI_8189_H */
