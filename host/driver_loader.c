/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Runtime loader for driver shared objects.
 *
 * The host binary carries the cfg80211/mac80211 core and LinuxKPI, not the
 * device drivers.  Driver objects live in a directory next to the binary and
 * expose a small descriptor through the wifi_driver_module symbol.  The
 * loader resolves that descriptor, calls the module init (which registers
 * its kernel-style USB driver entries), and keeps the handle alive for the
 * lifetime of the process.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_loader.h"
#include "tx_agg.h"
#include "tx_diag.h"
#include "wifi_driver_plugin.h"

#define HOST_MAX_DRIVER_MODULES 16u

struct host_loaded_driver {
    void *handle;
    const struct wifi_driver_module *module;
};

static struct host_loaded_driver host_drivers[HOST_MAX_DRIVER_MODULES];
static unsigned int host_driver_count;

static int host_driver_so_filter(const struct dirent *entry)
{
    size_t len = strlen(entry->d_name);

    return len > 3u && strcmp(entry->d_name + len - 3u, ".so") == 0;
}

static void host_driver_free_names(struct dirent **names, int count)
{
    int i;

    for (i = 0; i < count; i++)
        free(names[i]);
    free(names);
}

static int host_driver_add(const char *path)
{
    struct host_loaded_driver *slot;
    union {
        void *ptr;
        const struct wifi_driver_module *(*entry)(void);
    } symbol;
    const struct wifi_driver_module *module;
    void *handle;
    int rc;

    if (host_driver_count >= HOST_MAX_DRIVER_MODULES) {
        fprintf(stderr, "host: too many driver modules (limit %u)\n", HOST_MAX_DRIVER_MODULES);
        return -1;
    }
    handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        fprintf(stderr, "host: cannot load driver %s: %s\n", path, dlerror());
        return -1;
    }
    symbol.ptr = dlsym(handle, WIFI_DRIVER_MODULE_SYMBOL);
    if (symbol.ptr == NULL) {
        fprintf(stderr, "host: driver %s does not export %s\n", path, WIFI_DRIVER_MODULE_SYMBOL);
        dlclose(handle);
        return -1;
    }
    module = symbol.entry();
    if (module == NULL || module->api_version != WIFI_DRIVER_PLUGIN_API) {
        fprintf(stderr, "host: driver %s has an incompatible module API\n", path);
        dlclose(handle);
        return -1;
    }
    if (module->init != NULL) {
        rc = module->init();
        if (rc != 0) {
            fprintf(stderr, "host: driver %s init failed (%d)\n", path, rc);
            dlclose(handle);
            return -1;
        }
    }
    slot = &host_drivers[host_driver_count];
    slot->handle = handle;
    slot->module = module;
    host_driver_count++;
    fprintf(stderr, "host: loaded driver module '%s' from %s\n", module->name != NULL ? module->name : "?", path);

    return 0;
}

int host_drivers_load(const char *directory)
{
    struct dirent **names = NULL;
    int count;
    int i;

    if (directory == NULL || directory[0] == '\0') {
        fprintf(stderr, "host: driver directory is empty\n");
        return -1;
    }
    count = scandir(directory, &names, host_driver_so_filter, alphasort);
    if (count < 0) {
        fprintf(stderr, "host: cannot scan driver directory %s: %s\n", directory, strerror(errno));
        return -1;
    }
    if (count == 0) {
        fprintf(stderr, "host: no driver modules (*.so) in %s\n", directory);
        host_driver_free_names(names, count);
        return -1;
    }
    for (i = 0; i < count; i++) {
        char path[PATH_MAX];
        int len;

        len = snprintf(path, sizeof(path), "%s/%s", directory, names[i]->d_name);
        if (len < 0 || (size_t)len >= sizeof(path)) {
            fprintf(stderr, "host: driver path under %s is too long\n", directory);
            host_driver_free_names(names, count);
            return -1;
        }
        if (host_driver_add(path) != 0) {
            host_driver_free_names(names, count);
            return -1;
        }
    }
    host_driver_free_names(names, count);
    return 0;
}

static const struct wifi_driver_ops *host_driver_ops_for(struct net_device *dev)
{
    unsigned int i;

    for (i = 0; i < host_driver_count; i++) {
        const struct wifi_driver_ops *ops = host_drivers[i].module->ops;

        if (ops != NULL && ops->owns != NULL && ops->owns(dev))
            return ops;
    }
    return NULL;
}

int host_tx_agg_set_hold(struct net_device *dev, unsigned int hold_us)
{
    const struct wifi_driver_ops *ops = host_driver_ops_for(dev);

    if (ops == NULL || ops->tx_agg_set_hold == NULL)
        return -1;
    return ops->tx_agg_set_hold(dev, hold_us);
}

void host_tx_diag_dump(struct net_device *dev, const unsigned char bssid[6])
{
    const struct wifi_driver_ops *ops = host_driver_ops_for(dev);

    if (ops != NULL && ops->tx_diag_dump != NULL)
        ops->tx_diag_dump(dev, bssid);
}
