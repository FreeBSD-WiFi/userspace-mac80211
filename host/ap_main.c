/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host userspace AP entry: bring the real cfg80211/mac80211/rtw88 stack up
 * as an AP and run the in-process hostapd 2.12 MLME over it.
 *
 * Like the station entry this is a normal hosted ELF with no kernel mac80211
 * involvement.  The radio is claimed through libusb, the interface is changed
 * to NL80211_IFTYPE_AP, and hostapd is configured and enabled through the
 * programmatic runtime in ports/hostap/.  TAP is the Ethernet presentation of
 * the AP's in-process netdev; DHCP/IP services stay in the host network stack.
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
#include "linux80211/hostap_ap.h"
#include "linux80211/hostap_drv.h"
#include "linux80211/nl80211_probe.h"
#include "lkpinetif_seam.h"
#include "tap_netdev.h"
#include "host_common.h"

#include <linux/netdevice.h>
#include <linux/ieee80211.h>
#include <net/cfg80211.h>
#include <net/mac80211.h>
#include <net/net_namespace.h>

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [options]\n"
            "  --ssid SSID            AP SSID (required, 1-32 bytes)\n"
            "  --open                 open network (otherwise WPA2-PSK/CCMP)\n"
            "  --psk PASS             WPA2 passphrase on the command line\n"
            "  --psk-file FILE        WPA2 passphrase file, 8-63 chars\n"
            "  --freq MHZ             AP channel frequency (default: 2432)\n"
            "  --tap NAME             TAP interface name (default: uwifi0)\n"
            "  --run-seconds SEC      exit SEC after AP/TAP is up (0 = until Ctrl-C)\n"
            "  --chip NAME            rtl8822bu | rtl8821cu (default: probe both)\n"
            "  --fw-dir DIR           firmware directory (default: found from the tree)\n"
            "  --driver-dir DIR       driver module directory (default: <exe-dir>/drivers\n"
            "                          or $WIFI_DRIVER_DIR)\n"
            "  --init-only            initialise the userspace stack and exit\n"
            "  --help                 this text\n"
            "\n"
            "Run as a user with access to the USB device.  The kernel rtw88 driver\n"
            "must not own the adapter (blacklist/unbind it first).\n",
            argv0);
}

static int ap_run(struct radio *radio, const char *ssid, const char *psk, unsigned int freq, const char *tap_name,
                  unsigned int run_seconds)
{
    struct wireless_dev *wdev = radio->dev->ieee80211_ptr;
    struct wiphy *wiphy = wdev != NULL ? wdev->wiphy : NULL;
    struct ieee80211_channel *chan;
    struct cfg80211_chan_def chandef;
    struct lkpi_hostap_cfg cfg;
    unsigned char mac[6];
    char actual[64];
    uint64_t end_ms;
    unsigned int last_sta = 0xffffffffu;
    unsigned int eapol_tx, eapol_rx, drop, ptk, gtk, fail;
    int can_beacon = 0;
    int rc, link_freq;

    if (wiphy == NULL) {
        fprintf(stderr, "host-ap: wlan0 has no wiphy\n");
        return 1;
    }
    chan = ieee80211_get_channel(wiphy, (int)freq);
    if (chan != NULL) {
        cfg80211_chandef_create(&chandef, chan, NL80211_CHAN_HT20);
        can_beacon = cfg80211_reg_can_beacon(wiphy, &chandef, NL80211_IFTYPE_AP) ? 1 : 0;
    }
    if (chan == NULL || !can_beacon) {
        fprintf(stderr, "host-ap: channel %u is not beaconable (present=%d can_beacon=%d)\n", freq,
                chan != NULL ? 1 : 0, can_beacon);
        return 1;
    }
    fprintf(stderr, "host-ap: channel freq=%u can_beacon=1\n", freq);

    if (netif_running(radio->dev))
        (void)dev_close(radio->dev);
    rc = lkpi_nl80211_set_interface(radio->dev, NL80211_IFTYPE_AP);
    if (rc != 0 || lkpi_nl80211_iftype(radio->dev) != NL80211_IFTYPE_AP) {
        fprintf(stderr, "host-ap: set_interface rc=%d type=%d\n", rc, lkpi_nl80211_iftype(radio->dev));
        return 1;
    }
    rc = dev_open(radio->dev);
    if (rc != 0) {
        fprintf(stderr, "host-ap: dev_open rc=%d\n", rc);
        return 1;
    }
    if (lkpinetif_bind("wlan0") != 0) {
        fprintf(stderr, "host-ap: lkpinetif_bind(wlan0) failed\n");
        return 1;
    }
    if (lkpi_hostap_drv_open("wlan0") != 0) {
        fprintf(stderr, "host-ap: hostap driver has no wlan0 netdev\n");
        return 1;
    }
    if (lkpinetif_hwaddr(mac) != 0) {
        fprintf(stderr, "host-ap: cannot read wlan0 MAC\n");
        return 1;
    }
    fprintf(stderr, "host-ap: radio ready netdev=wlan0 mac=%02x:%02x:%02x:%02x:%02x:%02x\n", mac[0], mac[1], mac[2],
            mac[3], mac[4], mac[5]);

    memset(&cfg, 0, sizeof(cfg));
    cfg.ifname = "wlan0";
    cfg.ssid = ssid;
    cfg.channel = (unsigned int)ieee80211_frequency_to_channel((int)freq);
    cfg.beacon_int = 100;
    cfg.dtim = 2;
    cfg.passphrase = psk;
    cfg.freq_mhz = freq;
    cfg.hw_mode = freq >= 5000u ? LKPI_HOSTAP_MODE_11A : LKPI_HOSTAP_MODE_11G;
    fprintf(stderr, "host-ap: starting ssid=%s mode=%s freq=%u\n", ssid, psk != NULL ? "wpa2-psk" : "open", freq);
    rc = lkpi_hostap_start(&cfg);
    fprintf(stderr, "host-ap: hostap start rc=%d ready=%d\n", rc, lkpi_hostap_ready());
    if (rc != 0 || !lkpi_hostap_ready()) {
        fprintf(stderr, "host-ap: FAIL hostap start rc=%d\n", rc);
        return 1;
    }
    if (host_tap_open(tap_name, mac, actual, sizeof(actual)) != 0) {
        fprintf(stderr, "host-ap: cannot create TAP interface %s\n", tap_name);
        lkpi_hostap_stop();
        return 1;
    }
    if (host_tap_start() != 0) {
        fprintf(stderr, "host-ap: cannot start TAP bridge\n");
        host_tap_stop();
        lkpi_hostap_stop();
        return 1;
    }
    fprintf(stderr, "host-ap: TAP %s is up mac=%02x:%02x:%02x:%02x:%02x:%02x\n", actual, mac[0], mac[1], mac[2], mac[3],
            mac[4], mac[5]);
    fprintf(stderr,
            "host-ap: configure %s in the host network stack (DHCP server, "
            "or ifconfig/ip addr)\n",
            actual);
    printf("host-ap: READY tap=%s\n", actual);
    fflush(stdout);

    end_ms = 0;
    if (run_seconds != 0u)
        end_ms = host_now_ms() + (uint64_t)run_seconds * 1000u;
    while (!g_stop) {
        unsigned int sta;

        (void)lkpi_hostap_poll();
        sta = (unsigned int)lkpi_hostap_sta_count();
        if (sta != last_sta) {
            fprintf(stderr, "host-ap: stations=%u\n", sta);
            last_sta = sta;
        }
        if (g_diag != 0) {
            g_diag = 0;
            lkpi_hostap_key_counts(&ptk, &gtk, &fail);
            lkpi_hostap_eapol_counts(&eapol_tx, &eapol_rx, &drop);
            fprintf(stderr,
                    "host-ap: sta=%u wpa2_sta=%d key ptk=%u gtk=%u "
                    "fail=%u eapol tx=%u rx=%u drop=%u\n",
                    sta, lkpi_hostap_wpa2_sta_count(), ptk, gtk, fail, eapol_tx, eapol_rx, drop);
        }
        if (end_ms != 0u && host_now_ms() >= end_ms)
            break;
        (void)lkpi_os_delay(100u);
    }
    lkpi_hostap_stop();
    host_tap_stop();
    link_freq = lkpi_nl80211_link_freq(radio->dev);
    fprintf(stderr, "host-ap: link freq=%d stopped\n", link_freq);
    return 0;
}

int main(int argc, char **argv)
{
    const struct host_chip *want = NULL;
    const char *ssid = NULL;
    const char *fw_dir = NULL;
    const char *psk_arg = NULL;
    const char *psk_file = NULL;
    const char *driver_dir = NULL;
    const char *tap_name = "uwifi0";
    unsigned int freq = 2432u;
    unsigned int run_seconds = 0u;
    int init_only = 0;
    int open_network = 0;
    char psk_buf[64];
    const char *psk = NULL;
    struct radio radio = { 0 };
    unsigned int freq_set = 0;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--init-only") == 0) {
            init_only = 1;
        } else if (strcmp(argv[i], "--open") == 0) {
            open_network = 1;
        } else if (strcmp(argv[i], "--ssid") == 0 && i + 1 < argc) {
            ssid = argv[++i];
        } else if (strcmp(argv[i], "--freq") == 0 && i + 1 < argc) {
            freq = (unsigned int)strtoul(argv[++i], NULL, 10);
            freq_set = 1;
        } else if (strcmp(argv[i], "--psk") == 0 && i + 1 < argc) {
            psk_arg = argv[++i];
        } else if (strcmp(argv[i], "--psk-file") == 0 && i + 1 < argc) {
            psk_file = argv[++i];
        } else if (strcmp(argv[i], "--tap") == 0 && i + 1 < argc) {
            tap_name = argv[++i];
        } else if (strcmp(argv[i], "--run-seconds") == 0 && i + 1 < argc) {
            run_seconds = (unsigned int)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--chip") == 0 && i + 1 < argc) {
            want = host_find_chip(argv[++i]);
            if (want == NULL) {
                fprintf(stderr, "host-ap: unknown chip '%s'\n", argv[i]);
                return 2;
            }
        } else if (strcmp(argv[i], "--fw-dir") == 0 && i + 1 < argc) {
            fw_dir = argv[++i];
        } else if (strcmp(argv[i], "--driver-dir") == 0 && i + 1 < argc) {
            driver_dir = argv[++i];
        } else if (strcmp(argv[i], "--ssid") == 0 || strcmp(argv[i], "--freq") == 0 || strcmp(argv[i], "--psk") == 0 ||
                   strcmp(argv[i], "--psk-file") == 0 || strcmp(argv[i], "--tap") == 0 ||
                   strcmp(argv[i], "--run-seconds") == 0 || strcmp(argv[i], "--chip") == 0 ||
                   strcmp(argv[i], "--fw-dir") == 0 || strcmp(argv[i], "--driver-dir") == 0) {
            fprintf(stderr, "host-ap: option %s needs a value\n", argv[i]);
            usage(argv[0]);
            return 2;
        } else {
            fprintf(stderr, "host-ap: unknown option '%s'\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
    }
    if (fw_dir == NULL)
        fw_dir = host_default_fw_dir();
    if (init_only)
        goto stack_init;
    if (ssid == NULL || ssid[0] == '\0') {
        fprintf(stderr, "host-ap: --ssid is required\n");
        return 2;
    }
    if (strlen(ssid) > 32u) {
        fprintf(stderr, "host-ap: SSID must be 1-32 bytes\n");
        return 2;
    }
    if (freq_set && freq == 0u) {
        fprintf(stderr, "host-ap: --freq must be a channel frequency\n");
        return 2;
    }
    if (open_network && (psk_arg != NULL || psk_file != NULL)) {
        fprintf(stderr, "host-ap: --open and a WPA2 passphrase are mutually exclusive\n");
        return 2;
    }
    if (!open_network && psk_arg == NULL && psk_file == NULL) {
        fprintf(stderr, "host-ap: use --open or --psk/--psk-file for the AP\n");
        return 2;
    }
    if (psk_arg != NULL && psk_file != NULL) {
        fprintf(stderr, "host-ap: use either --psk or --psk-file, not both\n");
        return 2;
    }
    if (psk_arg != NULL) {
        psk = psk_arg;
    } else if (psk_file != NULL) {
        if (host_read_psk_file(psk_file, psk_buf, sizeof(psk_buf)) != 0)
            return 2;
        psk = psk_buf;
    }
    if (psk != NULL) {
        if (strlen(psk) < 8u || strlen(psk) > 63u) {
            fprintf(stderr, "host-ap: WPA2 passphrase must be 8-63 characters\n");
            return 2;
        }
    }
    if (tap_name == NULL || tap_name[0] == '\0') {
        fprintf(stderr, "host-ap: --tap needs a name\n");
        return 2;
    }
stack_init:
    if (host_stack_init(driver_dir) != 0)
        return 1;
    host_stack_report();
    if (init_only)
        return 0;

    if (host_install_signals() != 0)
        fprintf(stderr, "host-ap: cannot install signal handlers\n");
    if (host_radio_open(want, fw_dir, &radio) != 0) {
        fprintf(stderr, "host-ap: no supported RTL8822BU/RTL8821CU radio available\n");
        return 1;
    }
    return ap_run(&radio, ssid, psk, freq, tap_name, run_seconds);
}
