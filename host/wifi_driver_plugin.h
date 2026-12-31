/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef HOST_WIFI_DRIVER_PLUGIN_H
#define HOST_WIFI_DRIVER_PLUGIN_H

#include <stdint.h>

#define WIFI_DRIVER_PLUGIN_API 1u
#define WIFI_DRIVER_MODULE_SYMBOL "wifi_driver_module"

struct net_device;

/*
 * Optional host-side operations a driver module can provide.  The generic
 * loader only calls them after owns() confirms that the netdev belongs to the
 * driver's wiphy.
 */
struct wifi_driver_ops {
    int (*owns)(struct net_device *dev);
    int (*tx_agg_set_hold)(struct net_device *dev, unsigned int hold_us);
    void (*tx_diag_dump)(struct net_device *dev, const unsigned char bssid[6]);
};

struct wifi_driver_module {
    uint32_t api_version;
    const char *name;
    int (*init)(void);
    void (*exit)(void);
    const struct wifi_driver_ops *ops;
};

#endif /* HOST_WIFI_DRIVER_PLUGIN_H */
