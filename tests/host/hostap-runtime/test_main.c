/* SPDX-License-Identifier: BSD-3-Clause */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "linux80211/hostap_ap.h"
#include "linux80211/hostap_drv.h"
#include "stub.h"

struct test_case {
    const char *name;
    const char *ssid;
    const char *psk;
    unsigned int freq_mhz;
    int privacy;
};

static const struct test_case cases[] = {
    { "open-2g", "hostap-open", NULL, 2432u, 0 },
    { "wpa2-2g", "hostap-wpa2", "correcthorsebattery", 2432u, 1 },
    { "open-5g", "hostap-5g", NULL, 5180u, 0 },
};

static int run_case(const struct test_case *tc)
{
    struct lkpi_hostap_cfg cfg;
    int rc;

    memset(&cfg, 0, sizeof(cfg));
    cfg.ifname = "wlan0";
    cfg.ssid = tc->ssid;
    cfg.passphrase = tc->psk;
    cfg.freq_mhz = tc->freq_mhz;
    cfg.channel = tc->freq_mhz == 2432u ? 5u : 36u;
    cfg.beacon_int = 100u;
    cfg.dtim = 2u;
    cfg.hw_mode = tc->freq_mhz >= 5000u ? LKPI_HOSTAP_MODE_11A : LKPI_HOSTAP_MODE_11G;

    hostap_stub_reset();
    rc = lkpi_hostap_start(&cfg);
    if (rc != 0) {
        fprintf(stderr, "test: %s start rc=%d\n", tc->name, rc);
        return 1;
    }
    if (!lkpi_hostap_ready()) {
        fprintf(stderr, "test: %s not ready\n", tc->name);
        lkpi_hostap_stop();
        return 1;
    }
    if (hostap_stub_set_ap_calls() == 0) {
        fprintf(stderr, "test: %s set_ap not called\n", tc->name);
        lkpi_hostap_stop();
        return 1;
    }
    if ((hostap_stub_last_privacy() != 0) != (tc->privacy != 0)) {
        fprintf(stderr, "test: %s privacy=%d expected %s\n", tc->name, hostap_stub_last_privacy(),
                tc->privacy ? "nonzero" : "zero");
        lkpi_hostap_stop();
        return 1;
    }
    lkpi_hostap_stop();
    if (lkpi_hostap_ready()) {
        fprintf(stderr, "test: %s still ready after stop\n", tc->name);
        return 1;
    }
    if (hostap_stub_stop_ap_calls() == 0) {
        fprintf(stderr, "test: %s stop_ap not called\n", tc->name);
        return 1;
    }
    printf("test: %s PASS\n", tc->name);
    return 0;
}

int main(void)
{
    unsigned int i;
    int fail = 0;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        fail |= run_case(&cases[i]);
    printf("test: %s\n", fail == 0 ? "PASS" : "FAIL");
    return fail != 0;
}
