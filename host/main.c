/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host userspace entry: run the real cfg80211/mac80211/rtw88 stack from this
 * process, claim a Realtek USB radio through libusb, and drive a scan through
 * cfg80211's own nl80211 handler chain.
 *
 * There is deliberately no kernel mac80211 involvement.  The network device
 * and wiphy are the stack's own objects inside this process; the only hardware
 * access is the libusb backend.  The scan command is the same attribute
 * stream `iw` would send, dispatched by LinuxKPI's nl80211 probe bridge (there
 * is no kernel generic-netlink socket to receive it from).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "lkpi_os.h"
#include "linuxkpi_core.h"
#include "linux80211/hostap_drv.h"
#include "linux80211/nl80211_probe.h"
#include "linux80211/sta_drv.h"
#include "lkpinetif_seam.h"
#include "fw_registry.h"
#include "tap_netdev.h"
#include "tx_agg.h"
#include "tx_diag.h"
#include "usb_libusb.h"

#include "host_common.h"
#include "sta_link_proto.h"
#include "sta_link_server.h"

#include <linux/usb.h>
#include <linux/netdevice.h>
#include <linux/ieee80211.h>
#include <net/cfg80211.h>
#include <net/mac80211.h>
#include <net/net_namespace.h>

#include "linuxkpi_usb.h"
#include "host_platform.h"

#define HOST_MAX_BSS     64
#define HOST_CAP_PRIVACY 0x0010

struct host_bss {
    unsigned char bssid[6];
    unsigned char ssid[33];
    unsigned int ssid_len;
    int freq;
    int signal;
    int beacon_int;
    int capability;
};

struct host_bss_list {
    struct host_bss rows[HOST_MAX_BSS];
    unsigned int n;
    const char *filter;
    size_t filter_len;
};

static void host_bss_iter(struct wiphy *wiphy, struct cfg80211_bss *bss, void *data)
{
    struct host_bss_list *list = data;
    const struct cfg80211_bss_ies *ies;
    const u8 *ie;
    struct host_bss *row;

    (void)wiphy;
    if (list == NULL || bss == NULL)
        return;
    ies = rcu_dereference(bss->ies);
    if (ies == NULL)
        return;
    ie = cfg80211_find_ie(WLAN_EID_SSID, ies->data, ies->len);
    if (ie == NULL || ie[1] > 32u)
        return;
    if (list->filter != NULL) {
        if ((size_t)ie[1] != list->filter_len)
            return;
        if (list->filter_len != 0u && memcmp(ie + 2, list->filter, list->filter_len) != 0)
            return;
    }
    if (list->n >= HOST_MAX_BSS)
        return;
    row = &list->rows[list->n];
    memset(row, 0, sizeof(*row));
    memcpy(row->bssid, bss->bssid, 6);
    row->ssid_len = ie[1];
    if (row->ssid_len != 0u)
        memcpy(row->ssid, ie + 2, row->ssid_len);
    row->freq = bss->channel != NULL ? bss->channel->center_freq : 0;
    row->signal = bss->signal;
    row->beacon_int = bss->beacon_interval;
    row->capability = bss->capability;
    list->n++;
}

static unsigned int bss_snapshot(struct wiphy *wiphy, struct host_bss_list *list, const char *filter)
{
    memset(list, 0, sizeof(*list));
    if (filter != NULL && filter[0] != '\0') {
        list->filter = filter;
        list->filter_len = strlen(filter);
    }
    cfg80211_bss_iter(wiphy, NULL, host_bss_iter, list);
    return list->n;
}

static void print_bss_list(const struct host_bss_list *list)
{
    unsigned int i;

    printf("mac80211: %u BSS\n", list->n);
    for (i = 0; i < list->n; i++) {
        const struct host_bss *b = &list->rows[i];
        char ssid[33];
        int sig = b->signal;
        int sig_abs = sig < 0 ? -sig : sig;
        unsigned int j;

        for (j = 0; j < b->ssid_len; j++)
            ssid[j] = (b->ssid[j] >= 0x20u && b->ssid[j] < 0x7fu) ? (char)b->ssid[j] : '?';
        ssid[b->ssid_len] = '\0';
        printf("mac80211: BSS %02x:%02x:%02x:%02x:%02x:%02x "
               "freq=%d signal=%s%d.%02d dBm beacon=%d privacy=%d "
               "ssid=\"%s\"\n",
               b->bssid[0], b->bssid[1], b->bssid[2], b->bssid[3], b->bssid[4], b->bssid[5], b->freq,
               sig < 0 ? "-" : "", sig_abs / 100, sig_abs % 100, b->beacon_int,
               (b->capability & HOST_CAP_PRIVACY) != 0 ? 1 : 0, b->ssid_len != 0u ? ssid : "<hidden>");
    }
}

enum host_ba_mode {
    HOST_BA_AUTO = 0,
    HOST_BA_ALWAYS,
    HOST_BA_OFF,
};

/*
 * Arm the station's best-effort TX block-ack session.  rtw88's own
 * rtw_txq_check_agg trigger chain does not establish one on this port, so the
 * data TID stayed unaggregated.  The board station layer starts TIDs 1..7
 * before TID 0 because the AP's TID-0 ADDBA can come up disabled when it is the
 * first request; on the host's bench AP TID 0 alone works, and leaving TIDs
 * 1..7 armed makes a later uplink phase stall (the same T2 tx_stuck shape the
 * board notes record).
 *
 * The board's delivery policy also stops TX BA before an uplink phase and
 * rearms it for a later downlink.  The default host policy below follows that
 * direction rule: BA is armed only for downlink traffic and torn down when
 * uplink dominates or the link goes idle.  --ba-mode always keeps the
 * high-throughput arm from the first version (and its stall risk), while
 * --ba-mode off never arms it.
 */
static int host_ba_station(struct net_device *dev, const unsigned char bssid[6], struct ieee80211_sta **out)
{
    struct ieee80211_vif *vif;

    if (dev == NULL || dev->ieee80211_ptr == NULL || out == NULL)
        return -1;
    vif = wdev_to_ieee80211_vif(dev->ieee80211_ptr);
    if (vif == NULL)
        return -1;
    *out = ieee80211_find_sta(vif, bssid);
    return *out != NULL ? 0 : -1;
}

static int host_tx_ba_start(struct net_device *dev, const unsigned char bssid[6], const char *why)
{
    struct ieee80211_sta *sta;
    int rc;

    if (host_ba_station(dev, bssid, &sta) != 0) {
        fprintf(stderr, "host: BA %s: station not found\n", why);
        return -1;
    }
    rc = ieee80211_start_tx_ba_session(sta, 0u, 0);
    fprintf(stderr, "host: BA %s tid=0 rc=%d\n", why, rc);
    return (rc == 0 || rc == -EAGAIN) ? 0 : -1;
}

static void host_tx_ba_stop(struct net_device *dev, const unsigned char bssid[6], const char *why)
{
    struct ieee80211_sta *sta;
    int rc;

    if (host_ba_station(dev, bssid, &sta) != 0) {
        fprintf(stderr, "host: BA %s: station not found\n", why);
        return;
    }
    rc = ieee80211_stop_tx_ba_session(sta, 0u);
    fprintf(stderr, "host: BA %s tid=0 rc=%d\n", why, rc);
}

/*
 * One direction-policy tick (100 ms).  Compare the TAP byte deltas in the two
 * directions: downlink traffic is mostly RX bytes (the host only sends TCP
 * ACKs back), uplink traffic is mostly TX bytes.  BA is armed after two
 * downlink ticks and torn down on the first uplink-dominant tick or after two
 * idle ticks.  Keeping the arm off an uplink phase is the board-proven
 * avoidance for the tx_stuck family.
 */
static void host_ba_policy_tick(struct net_device *dev, const unsigned char bssid[6], int *active, int *failed,
                                uint64_t *prev_tx, uint64_t *prev_rx, unsigned int *rx_streak,
                                unsigned int *idle_streak)
{
    uint64_t tx = host_tap_tx_bytes();
    uint64_t rx = host_tap_rx_bytes();
    uint64_t dtx = tx - *prev_tx;
    uint64_t drx = rx - *prev_rx;

    *prev_tx = tx;
    *prev_rx = rx;

    if (!*active && !*failed && drx > 65536u && drx > dtx * 2u) {
        *idle_streak = 0;
        if (++*rx_streak >= 2u) {
            *rx_streak = 0;
            if (host_tx_ba_start(dev, bssid, "auto on") == 0)
                *active = 1;
            else
                *failed = 1;
        }
        return;
    }
    if (*active && dtx > 65536u && dtx > drx * 2u) {
        *rx_streak = 0;
        *idle_streak = 0;
        host_tx_ba_stop(dev, bssid, "auto off");
        *active = 0;
        return;
    }
    if (drx < 16384u && dtx < 16384u) {
        *rx_streak = 0;
        if (++*idle_streak >= 2u && *active) {
            host_tx_ba_stop(dev, bssid, "auto idle off");
            *active = 0;
            *idle_streak = 0;
        }
        return;
    }
    *rx_streak = 0;
    *idle_streak = 0;
}

static void serve_reset_client(struct sta_link_server *srv)
{
    int active = sta_link_server_client_active(srv);

    sta_link_server_client_close(srv);
    if (active)
        (void)lkpi_sta_drv_disconnect(3u);
}

/*
 * Station role: serve the Unix-socket station link, wait for wpa_supplicant
 * to reach the link-ready state, then expose the in-process station through
 * TAP.  A supplicant disconnect tears the TAP down and the server returns to
 * accept a new client; the radio and the stack stay up.
 */
static int run_serve(struct net_device *dev, const char *control_path, const char *event_path, const char *eapol_path,
                     const char *tap_name, unsigned int run_seconds, int ba_mode)
{
    struct sta_link_server *srv;
    char err[256] = "";
    int fail = 0;

    srv = sta_link_server_start(control_path, event_path, eapol_path, err, sizeof(err));
    if (srv == NULL) {
        fprintf(stderr, "host: %s\n", err);
        return -1;
    }
    fprintf(stderr, "host: station link listening control=%s event=%s eapol=%s\n", control_path, event_path,
            eapol_path);

    for (;;) {
        unsigned char connected_bssid[6];
        unsigned char mac[6];
        char actual[64];
        uint64_t prev_tx = 0, prev_rx = 0, end_ms = 0;
        unsigned int rx_streak = 0, idle_streak = 0;
        int ba_active = 0, ba_start_failed = 0;
        int ready = 0;
        int timed_out = 0;
        int rc;

        if (g_stop)
            break;
        while (!g_stop && !sta_link_server_client_active(srv)) {
            rc = sta_link_server_accept(srv, 100);
            if (rc < 0) {
                fprintf(stderr, "host: station link accept failed\n");
                fail = 1;
                goto out;
            }
            if (rc > 0) {
                fprintf(stderr, "host: supplicant connected\n");
                break;
            }
        }
        if (g_stop)
            break;

        while (!g_stop) {
            if (sta_link_server_link_ready(srv)) {
                ready = 1;
                break;
            }
            if (sta_link_server_client_gone(srv)) {
                fprintf(stderr, "host: supplicant disconnected before link ready\n");
                break;
            }
            (void)lkpi_os_delay(100u);
        }
        if (g_stop)
            break;
        if (!ready) {
            serve_reset_client(srv);
            continue;
        }

        memset(connected_bssid, 0, sizeof(connected_bssid));
        if (lkpi_sta_drv_connected(connected_bssid) != 1) {
            fprintf(stderr, "host: station is not connected after READY\n");
            serve_reset_client(srv);
            continue;
        }
        if (lkpinetif_hwaddr(mac) != 0) {
            fprintf(stderr, "host: cannot read wlan0 MAC\n");
            serve_reset_client(srv);
            continue;
        }
        if (host_tap_open(tap_name, mac, actual, sizeof(actual)) != 0) {
            fprintf(stderr, "host: cannot create TAP interface %s\n", tap_name);
            serve_reset_client(srv);
            continue;
        }
        if (host_tap_start() != 0) {
            fprintf(stderr, "host: cannot start TAP bridge\n");
            host_tap_stop();
            serve_reset_client(srv);
            continue;
        }
        fprintf(stderr, "host: TAP %s is up mac=%02x:%02x:%02x:%02x:%02x:%02x\n", actual, mac[0], mac[1], mac[2],
                mac[3], mac[4], mac[5]);
        fprintf(stderr, "host: BA mode=%s\n",
                ba_mode == HOST_BA_ALWAYS ? "always" :
                ba_mode == HOST_BA_OFF    ? "off" :
                                            "auto");
        if (ba_mode == HOST_BA_ALWAYS) {
            if (host_tx_ba_start(dev, connected_bssid, "initial") == 0)
                ba_active = 1;
        } else if (ba_mode == HOST_BA_AUTO) {
            prev_tx = host_tap_tx_bytes();
            prev_rx = host_tap_rx_bytes();
        }
        fprintf(stderr,
                "host: configure %s in the host network stack (DHCP client, "
                "or ifconfig/ip addr)\n",
                actual);
        printf("host: READY tap=%s\n", actual);
        fflush(stdout);
        if (run_seconds != 0u)
            end_ms = host_now_ms() + (uint64_t)run_seconds * 1000u;

        while (!g_stop) {
            if (sta_link_server_client_gone(srv)) {
                fprintf(stderr, "host: supplicant disconnected\n");
                break;
            }
            if (ba_mode == HOST_BA_AUTO)
                host_ba_policy_tick(dev, connected_bssid, &ba_active, &ba_start_failed, &prev_tx, &prev_rx, &rx_streak,
                                    &idle_streak);
            if (g_diag != 0) {
                g_diag = 0;
                fprintf(stderr, "host: TXDIAG requested at %llu ms\n", (unsigned long long)host_now_ms());
                host_tx_diag_dump(dev, connected_bssid);
            }
            if (end_ms != 0u && host_now_ms() >= end_ms) {
                timed_out = 1;
                break;
            }
            (void)lkpi_os_delay(100u);
        }
        host_tap_stop();
        if (timed_out) {
            fprintf(stderr, "host: run seconds reached\n");
            break;
        }
        serve_reset_client(srv);
    }

out:
    sta_link_server_stop(srv);
    return fail ? -1 : 0;
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [options]\n"
            "  --serve               expose the station through the Unix-socket link\n"
            "  --control-socket PATH station control socket (default: %s)\n"
            "  --event-socket PATH   station event socket (default: %s)\n"
            "  --eapol-socket PATH   EAPOL data socket (default: %s)\n"
            "  --tap NAME            TAP interface name (default: uwifi0)\n"
            "  --run-seconds SEC     exit SEC after TAP is up (0 = until Ctrl-C)\n"
            "  --ba-mode MODE        TX BA policy: auto (default), always, off\n"
            "  --tx-agg-us US        hold the rtw88 TX workqueue before draining\n"
            "                        so mac80211 can build A-MSDUs (default: %u;\n"
            "                        0 disables)\n"
            "  --chip NAME          rtl8822bu | rtl8821cu (default: probe both)\n"
            "  --fw-dir DIR         firmware directory (default: found from the tree)\n"
            "  --driver-dir DIR     driver module directory (default: <exe-dir>/drivers\n"
            "                        or $WIFI_DRIVER_DIR)\n"
            "  --ssid SSID          scan SSID\n"
            "  --freq MHZ           scan one channel\n"
            "  --timeout SEC        wait for scan results (default: 12)\n"
            "  --init-only          initialise the userspace stack and exit\n"
            "  --help               this text\n"
            "\n"
            "Station association is run by the standard wpa_supplicant process\n"
            "against --serve; use a wpa_supplicant.conf network block (see\n"
            "docs/ARCHITECTURE.md).  The old --connect/--open/--psk/--bssid/\n"
            "--join-timeout host options were removed.\n"
            "\n"
            "Run as a user with access to the USB device.  The kernel rtw88 driver\n"
            "must not own the adapter (blacklist/unbind it first).\n",
            argv0, STA_LINK_DEFAULT_CONTROL_SOCKET, STA_LINK_DEFAULT_EVENT_SOCKET, STA_LINK_DEFAULT_EAPOL_SOCKET,
            HOST_TX_AGG_DEFAULT_US);
}

int main(int argc, char **argv)
{
    const struct host_chip *want = NULL;
    const char *ssid = NULL;
    const char *fw_dir = NULL;
    const char *driver_dir = NULL;
    const char *tap_name = "uwifi0";
    const char *control_socket = STA_LINK_DEFAULT_CONTROL_SOCKET;
    const char *event_socket = STA_LINK_DEFAULT_EVENT_SOCKET;
    const char *eapol_socket = STA_LINK_DEFAULT_EAPOL_SOCKET;
    unsigned int freq = 0;
    unsigned int timeout = 12u;
    unsigned int run_seconds = 0u;
    unsigned int tx_agg_us = HOST_TX_AGG_DEFAULT_US;
    int init_only = 0;
    int serve_mode = 0;
    int ba_mode = HOST_BA_AUTO;
    int ba_mode_set = 0;
    int tx_agg_us_set = 0;
    int run_seconds_set = 0;
    int tap_set = 0;
    int timeout_set = 0;
    int control_set = 0;
    int event_set = 0;
    int eapol_set = 0;
    struct radio radio = { 0 };
    struct host_bss_list seen;
    struct wiphy *wiphy;
    uint64_t deadline;
    unsigned int scan_rc = 0;
    unsigned int tries;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--init-only") == 0) {
            init_only = 1;
        } else if (strcmp(argv[i], "--serve") == 0) {
            serve_mode = 1;
        } else if (strcmp(argv[i], "--connect") == 0 || strcmp(argv[i], "--open") == 0 ||
                   strcmp(argv[i], "--psk") == 0 || strcmp(argv[i], "--psk-file") == 0 ||
                   strcmp(argv[i], "--bssid") == 0 || strcmp(argv[i], "--join-timeout") == 0) {
            fprintf(stderr,
                    "host: %s was removed; run wifi-host --serve "
                    "and configure wpa_supplicant with a "
                    "wpa_supplicant.conf network block instead\n",
                    argv[i]);
            return 2;
        } else if (strcmp(argv[i], "--chip") == 0 && i + 1 < argc) {
            want = host_find_chip(argv[++i]);
            if (want == NULL) {
                fprintf(stderr, "host: unknown chip '%s'\n", argv[i]);
                return 2;
            }
        } else if (strcmp(argv[i], "--fw-dir") == 0 && i + 1 < argc) {
            fw_dir = argv[++i];
        } else if (strcmp(argv[i], "--driver-dir") == 0 && i + 1 < argc) {
            driver_dir = argv[++i];
        } else if (strcmp(argv[i], "--ssid") == 0 && i + 1 < argc) {
            ssid = argv[++i];
        } else if (strcmp(argv[i], "--freq") == 0 && i + 1 < argc) {
            freq = (unsigned int)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) {
            timeout = (unsigned int)strtoul(argv[++i], NULL, 10);
            timeout_set = 1;
        } else if (strcmp(argv[i], "--tap") == 0 && i + 1 < argc) {
            tap_name = argv[++i];
            tap_set = 1;
        } else if (strcmp(argv[i], "--control-socket") == 0 && i + 1 < argc) {
            control_socket = argv[++i];
            control_set = 1;
        } else if (strcmp(argv[i], "--event-socket") == 0 && i + 1 < argc) {
            event_socket = argv[++i];
            event_set = 1;
        } else if (strcmp(argv[i], "--eapol-socket") == 0 && i + 1 < argc) {
            eapol_socket = argv[++i];
            eapol_set = 1;
        } else if (strcmp(argv[i], "--run-seconds") == 0 && i + 1 < argc) {
            run_seconds = (unsigned int)strtoul(argv[++i], NULL, 10);
            run_seconds_set = 1;
        } else if (strcmp(argv[i], "--ba-mode") == 0 && i + 1 < argc) {
            const char *mode = argv[++i];

            if (strcmp(mode, "auto") == 0) {
                ba_mode = HOST_BA_AUTO;
            } else if (strcmp(mode, "always") == 0) {
                ba_mode = HOST_BA_ALWAYS;
            } else if (strcmp(mode, "off") == 0) {
                ba_mode = HOST_BA_OFF;
            } else {
                fprintf(stderr, "host: bad --ba-mode '%s'\n", mode);
                return 2;
            }
            ba_mode_set = 1;
        } else if (strcmp(argv[i], "--tx-agg-us") == 0 && i + 1 < argc) {
            tx_agg_us = (unsigned int)strtoul(argv[++i], NULL, 10);
            tx_agg_us_set = 1;
        } else if (strcmp(argv[i], "--fw-dir") == 0 || strcmp(argv[i], "--ssid") == 0 ||
                   strcmp(argv[i], "--freq") == 0 || strcmp(argv[i], "--timeout") == 0 ||
                   strcmp(argv[i], "--chip") == 0 || strcmp(argv[i], "--tap") == 0 ||
                   strcmp(argv[i], "--control-socket") == 0 || strcmp(argv[i], "--event-socket") == 0 ||
                   strcmp(argv[i], "--eapol-socket") == 0 || strcmp(argv[i], "--run-seconds") == 0 ||
                   strcmp(argv[i], "--ba-mode") == 0 || strcmp(argv[i], "--tx-agg-us") == 0 ||
                   strcmp(argv[i], "--driver-dir") == 0) {
            fprintf(stderr, "host: option %s needs a value\n", argv[i]);
            usage(argv[0]);
            return 2;
        } else {
            fprintf(stderr, "host: unknown option '%s'\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
    }
    if (fw_dir == NULL)
        fw_dir = host_default_fw_dir();
    if (tap_name == NULL || tap_name[0] == '\0') {
        fprintf(stderr, "host: --tap needs a name\n");
        return 2;
    }
    if (serve_mode) {
        if (ssid != NULL || freq != 0u || timeout_set) {
            fprintf(stderr, "host: --ssid/--freq/--timeout are scan-only\n");
            return 2;
        }
        if (host_install_signals() != 0) {
            fprintf(stderr, "host: cannot install signal handlers\n");
            return 1;
        }
    } else if (tap_set || control_set || event_set || eapol_set || run_seconds_set || ba_mode_set || tx_agg_us_set) {
        fprintf(stderr, "host: --tap/--control-socket/--event-socket/"
                        "--eapol-socket/--run-seconds/--ba-mode/--tx-agg-us need "
                        "--serve\n");
        return 2;
    }

    if (host_stack_init(driver_dir) != 0)
        return 1;
    host_stack_report();
    if (init_only)
        return 0;

    if (host_radio_open(want, fw_dir, &radio) != 0) {
        fprintf(stderr, "host: no supported RTL8822BU/RTL8821CU radio available\n");
        return 1;
    }
    wiphy = radio.dev->ieee80211_ptr != NULL ? radio.dev->ieee80211_ptr->wiphy : NULL;
    if (wiphy == NULL) {
        fprintf(stderr, "host: wlan0 has no wiphy\n");
        return 1;
    }
    fprintf(stderr, "host: radio ready netdev=wlan0 mac=%02x:%02x:%02x:%02x:%02x:%02x\n", radio.dev->dev_addr[0],
            radio.dev->dev_addr[1], radio.dev->dev_addr[2], radio.dev->dev_addr[3], radio.dev->dev_addr[4],
            radio.dev->dev_addr[5]);
    if (dev_open(radio.dev) != 0) {
        fprintf(stderr, "host: dev_open(wlan0) failed\n");
        return 1;
    }
    if (serve_mode) {
        if (lkpinetif_bind("wlan0") != 0) {
            fprintf(stderr, "host: lkpinetif_bind(wlan0) failed\n");
            return 1;
        }
        if (lkpi_hostap_drv_open("wlan0") != 0) {
            fprintf(stderr, "host: hostap driver has no wlan0 netdev\n");
            return 1;
        }
        if (tx_agg_us != 0u) {
            if (host_tx_agg_set_hold(radio.dev, tx_agg_us) != 0) {
                fprintf(stderr, "host: cannot set TX aggregation hold %u us; continuing without it\n", tx_agg_us);
            } else {
                fprintf(stderr, "host: TX aggregation hold=%u us\n", tx_agg_us);
            }
        }
        if (run_serve(radio.dev, control_socket, event_socket, eapol_socket, tap_name, run_seconds, ba_mode) != 0)
            return 1;
        return 0;
    }

    /*
	 * A previous scan or cfg80211's boot-time work can still hold the scan
	 * lock briefly; wait it out rather than treating -EBUSY as a failure.
	 */
    for (tries = 0; tries < 25u; tries++) {
        scan_rc = (unsigned int)lkpi_nl80211_trigger_scan(radio.dev, ssid, freq);
        if ((int)scan_rc == 0 || (int)scan_rc != -EBUSY)
            break;
        (void)lkpi_os_delay(200u);
    }
    fprintf(stderr, "host: scan trigger rc=%d ssid=%s freq=%u\n", (int)scan_rc, ssid != NULL ? ssid : "<wildcard>",
            freq);
    if ((int)scan_rc != 0)
        return 1;

    /*
	 * A directed scan can finish as soon as its target appears.  A wildcard
	 * sweep waits the full window so the list can collect every BSS the
	 * driver reported.  Results are read from cfg80211's own BSS database.
	 */
    deadline = host_now_ms() + (uint64_t)timeout * 1000u;
    for (;;) {
        unsigned int n = bss_snapshot(wiphy, &seen, ssid);

        if (n != 0u && ssid != NULL)
            break;
        if (host_now_ms() >= deadline)
            break;
        (void)lkpi_os_delay(250u);
    }
    print_bss_list(&seen);
    if (seen.n == 0u) {
        fprintf(stderr, "host: scan returned no matching BSS in %u s\n", timeout);
        return 1;
    }
    return 0;
}
