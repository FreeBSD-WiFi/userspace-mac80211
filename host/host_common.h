/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef HOST_COMMON_H
#define HOST_COMMON_H

#include <signal.h>
#include <stddef.h>
#include <stdint.h>

struct uwifi_libusb;
struct net_device;
struct usb_interface;
struct host_chip;

struct radio {
    struct usb_interface *intf;
    struct uwifi_libusb *usb;
    struct net_device *dev;
};

extern volatile sig_atomic_t g_stop;
extern volatile sig_atomic_t g_diag;

int host_install_signals(void);
uint64_t host_now_ms(void);
int host_stack_init(const char *driver_dir);
void host_stack_report(void);
const struct host_chip *host_find_chip(const char *name);
const char *host_default_fw_dir(void);
const char *host_default_driver_dir(void);
int host_radio_open(const struct host_chip *want, const char *fw_dir, struct radio *out);
int host_read_psk_file(const char *path, char *out, size_t outsz);
int host_parse_bssid(const char *text, unsigned char out[6]);

#endif /* HOST_COMMON_H */
