/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Loadable-module glue for the rtw88 driver.
 *
 * The rtw88 sources are built as a shared object.  The kernel-style
 * module_usb_driver() and module_init() records stay in .lkpi_module and
 * .lkpi_init, and the host executable's startup walkers cannot see sections
 * in a dlopen'd object.  This file walks the driver object's private anchors
 * when the loader calls the module init function.
 */
#include <stdint.h>
#include <stdio.h>

#include <linux/netdevice.h>
#include <linux/usb.h>
#include <net/mac80211.h>

#include "ieee80211_i.h"
#include "main.h"

#include "rtw88_host.h"
#include "wifi_driver_plugin.h"

typedef int (*rtw88_init_fn_t)(void);

extern void *__lw_driver_module_start[] __attribute__((weak));
extern void *__lw_driver_module_end[] __attribute__((weak));
extern rtw88_init_fn_t __lw_driver_init_start[] __attribute__((weak));
extern rtw88_init_fn_t __lw_driver_init_end[] __attribute__((weak));

static int rtw88_owns_netdev(struct net_device *dev)
{
    struct ieee80211_vif *vif;
    struct ieee80211_local *local;

    if (dev == NULL || dev->ieee80211_ptr == NULL)
        return 0;
    vif = wdev_to_ieee80211_vif(dev->ieee80211_ptr);
    if (vif == NULL)
        return 0;
    local = vif_to_sdata(vif)->local;
    return local != NULL && local->ops == &rtw_ops;
}

static int rtw88_module_init(void)
{
    void *const *module;
    rtw88_init_fn_t *init;
    unsigned int registered = 0u;

    if (__lw_driver_init_start != NULL && __lw_driver_init_end != NULL) {
        for (init = __lw_driver_init_start; init < __lw_driver_init_end; init++) {
            if (*init != NULL && (*init)() != 0)
                return -1;
        }
    }
    if (__lw_driver_module_start != NULL && __lw_driver_module_end != NULL) {
        for (module = __lw_driver_module_start; module < __lw_driver_module_end; module++) {
            if (*module == NULL)
                continue;
            if (usb_register((struct usb_driver *)*module) != 0)
                return -1;
            registered++;
        }
    }
    fprintf(stderr, "rtw88: registered %u USB driver(s)\n", registered);
    return 0;
}

static void rtw88_module_exit(void)
{
    void *const *module;

    if (__lw_driver_module_start == NULL || __lw_driver_module_end == NULL)
        return;
    for (module = __lw_driver_module_start; module < __lw_driver_module_end; module++) {
        if (*module != NULL)
            usb_deregister((struct usb_driver *)*module);
    }
}

static const struct wifi_driver_ops rtw88_host_ops = {
    .owns = rtw88_owns_netdev,
    .tx_agg_set_hold = rtw88_host_tx_agg_set_hold,
    .tx_diag_dump = rtw88_host_tx_diag_dump,
};

static const struct wifi_driver_module rtw88_driver_module = {
    .api_version = WIFI_DRIVER_PLUGIN_API,
    .name = "rtw88",
    .init = rtw88_module_init,
    .exit = rtw88_module_exit,
    .ops = &rtw88_host_ops,
};

__attribute__((visibility("default"))) const struct wifi_driver_module *wifi_driver_module(void)
{
    return &rtw88_driver_module;
}
