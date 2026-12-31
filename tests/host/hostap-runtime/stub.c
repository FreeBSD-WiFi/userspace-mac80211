/* SPDX-License-Identifier: BSD-3-Clause */
#include <stddef.h>
#include <string.h>

#include "linux80211/hostap_drv.h"
#include "lkpinetif_seam.h"
#include "stub.h"

static int set_ap_calls;
static int stop_ap_calls;
static int last_privacy;

void hostap_stub_reset(void)
{
    set_ap_calls = 0;
    stop_ap_calls = 0;
    last_privacy = 0;
}

int hostap_stub_set_ap_calls(void)
{
    return set_ap_calls;
}

int hostap_stub_stop_ap_calls(void)
{
    return stop_ap_calls;
}

int hostap_stub_last_privacy(void)
{
    return last_privacy;
}

int lkpi_hostap_drv_open(const char *ifname)
{
    return ifname != NULL ? 0 : -1;
}

void lkpi_hostap_drv_close(void)
{
}

const unsigned char *lkpi_hostap_drv_mac(void)
{
    static const unsigned char mac[6] = { 0x02, 0, 0, 0, 0, 1 };

    return mac;
}

int lkpi_hostap_drv_modes(struct lkpi_hostap_mode *modes, int max_modes)
{
    unsigned int i;

    if (modes == NULL || max_modes < 2)
        return -1;
    memset(modes, 0, sizeof(*modes) * 2u);

    modes[0].mode = LKPI_HOSTAP_MODE_11G;
    modes[0].num_channels = 11;
    for (i = 0; i < 11u; i++) {
        modes[0].channels[i].chan = (int)i + 1;
        modes[0].channels[i].freq = 2412 + (int)i * 5;
        modes[0].channels[i].allowed_bw = LKPI_HOSTAP_CHAN_WIDTH_20;
    }
    modes[0].num_rates = 8;
    {
        static const int rates[8] = { 10, 20, 55, 110, 60, 90, 120, 180 };

        for (i = 0; i < 8u; i++)
            modes[0].rates[i] = rates[i];
    }
    modes[0].ht_supported = 1;
    modes[0].ht_capab = 0x0020u; /* HT_CAP_INFO_SHORT_GI20MHZ */
    memset(modes[0].mcs_set, 0xff, 10);
    modes[0].a_mpdu_params = 0x17;

    modes[1].mode = LKPI_HOSTAP_MODE_11A;
    modes[1].num_channels = 4;
    for (i = 0; i < 4u; i++) {
        modes[1].channels[i].chan = 36 + (int)i * 4;
        modes[1].channels[i].freq = 5180 + (int)i * 20;
        modes[1].channels[i].allowed_bw = LKPI_HOSTAP_CHAN_WIDTH_20;
    }
    modes[1].num_rates = 8;
    for (i = 0; i < 8u; i++)
        modes[1].rates[i] = 60 + (int)i * 60;
    modes[1].ht_supported = 1;
    modes[1].ht_capab = 0x0020u;
    memset(modes[1].mcs_set, 0xff, 10);
    modes[1].a_mpdu_params = 0x17;
    return 2;
}

int lkpi_hostap_drv_chan_of(unsigned int freq_mhz)
{
    if (freq_mhz == 2432u)
        return 5;
    if (freq_mhz == 5180u)
        return 36;
    return 0;
}

int lkpi_hostap_drv_set_ap(const struct lkpi_hostap_ap_params *params)
{
    if (params == NULL || params->ssid == NULL || params->head == NULL)
        return -1;
    set_ap_calls++;
    last_privacy = params->privacy;
    return 0;
}

int lkpi_hostap_drv_stop_ap(void)
{
    stop_ap_calls++;
    return 0;
}

int lkpi_hostap_drv_send_mlme(const void *frame, size_t len, int noack)
{
    (void)frame;
    (void)len;
    (void)noack;
    return 0;
}

int lkpi_hostap_drv_sta_add(const struct lkpi_hostap_sta_add *sta)
{
    return sta != NULL ? 0 : -1;
}

int lkpi_hostap_drv_sta_del(const unsigned char *addr)
{
    return addr != NULL ? 0 : -1;
}

int lkpi_hostap_drv_sta_authorized(const unsigned char *addr, int authorized)
{
    (void)addr;
    (void)authorized;
    return 0;
}

int lkpi_hostap_drv_eapol_tx(const void *frame, size_t len)
{
    (void)frame;
    (void)len;
    return 0;
}

int lkpi_hostap_drv_set_key(const struct lkpi_hostap_key *key)
{
    return key != NULL ? 0 : -1;
}

int lkpi_hostap_drv_del_key(const unsigned char *addr, int key_idx)
{
    (void)addr;
    (void)key_idx;
    return 0;
}

void lkpinetif_set_eapol_sink(void (*fn)(const unsigned char src[6], const unsigned char *pdu, size_t len, void *arg),
                              void *arg)
{
    (void)fn;
    (void)arg;
}
