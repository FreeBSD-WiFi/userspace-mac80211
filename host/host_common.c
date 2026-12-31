/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Common host bring-up: chip/firmware selection, the libusb claim, signal
 * handling and the few CLI values both the station and AP entries share.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef __FreeBSD__
#include <sys/sysctl.h>
#include <sys/types.h>
#endif

#include "lkpi_os.h"
#include "linuxkpi_core.h"
#include "fw_registry.h"
#include "driver_loader.h"
#include "usb_libusb.h"
#include "linuxkpi_usb.h"
#include "host_platform.h"
#include "host_common.h"

#include <linux/usb.h>
#include <linux/netdevice.h>
#include <net/cfg80211.h>
#include <net/mac80211.h>
#include <net/net_namespace.h>

#define HOST_WIFI_VID 0x0bda

struct host_chip {
    const char *name;
    uint16_t vid;
    uint16_t pid;
    const char *fw_file;
    const char *fw_name;
};

struct host_chip_choice {
    const struct host_chip *chip;
    unsigned char *fw;
    size_t fw_len;
};

static const struct host_chip host_chips[] = {
    {
        .name = "rtl8822bu",
        .vid = HOST_WIFI_VID,
        .pid = 0xb82c,
        .fw_file = "rtw8822b_fw.bin",
        .fw_name = "rtw88/rtw8822b_fw.bin",
    },
    {
        .name = "rtl8821cu",
        .vid = HOST_WIFI_VID,
        .pid = 0xc820,
        .fw_file = "rtw8821c_fw.bin",
        .fw_name = "rtw88/rtw8821c_fw.bin",
    },
};

static struct host_chip_choice host_choice[sizeof(host_chips) / sizeof(host_chips[0])];

volatile sig_atomic_t g_stop;
volatile sig_atomic_t g_diag;

static void host_signal(int sig)
{
    if (sig == SIGUSR1)
        g_diag = 1;
    else
        g_stop = 1;
}

int host_install_signals(void)
{
    struct sigaction sa;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = host_signal;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) != 0 || sigaction(SIGTERM, &sa, NULL) != 0 || sigaction(SIGUSR1, &sa, NULL) != 0)
        return -1;
    return 0;
}

uint64_t host_now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int host_executable_path(char *buf, size_t len)
{
#ifdef __FreeBSD__
    int mib[4];
    size_t size;

    mib[0] = CTL_KERN;
    mib[1] = KERN_PROC;
    mib[2] = KERN_PROC_PATHNAME;
    mib[3] = -1;
    size = len;
    if (sysctl(mib, 4, buf, &size, NULL, 0) != 0 || size == 0u)
        return -1;
    buf[len - 1u] = '\0';
    return 0;
#else
    ssize_t n;

    n = readlink("/proc/self/exe", buf, len - 1u);
    if (n <= 0 || (size_t)n >= len)
        return -1;
    buf[n] = '\0';
    return 0;
#endif
}

const char *host_default_fw_dir(void)
{
    static char dir[PATH_MAX];
    char exe[PATH_MAX];
    char *slash;
    unsigned int i;

    if (host_executable_path(exe, sizeof(exe)) != 0)
        return "external/firmware/rtw88";
    slash = strrchr(exe, '/');
    if (slash == NULL)
        return "external/firmware/rtw88";
    *slash = '\0';

    for (i = 0; i < 10u; i++) {
        char probe[PATH_MAX];

        if (snprintf(probe, sizeof(probe), "%s/external/firmware/rtw88/rtw8822b_fw.bin", exe) < (int)sizeof(probe) &&
            access(probe, R_OK) == 0) {
            if (snprintf(dir, sizeof(dir), "%s/external/firmware/rtw88", exe) < (int)sizeof(dir))
                return dir;
            break;
        }
        slash = strrchr(exe, '/');
        if (slash == NULL || slash == exe)
            break;
        *slash = '\0';
    }
    return "external/firmware/rtw88";
}

const char *host_default_driver_dir(void)
{
    static char dir[PATH_MAX];
    const char *env = getenv("WIFI_DRIVER_DIR");
    char exe[PATH_MAX];
    char *slash;

    if (env != NULL && env[0] != '\0')
        return env;
    if (host_executable_path(exe, sizeof(exe)) != 0)
        return "drivers";
    slash = strrchr(exe, '/');
    if (slash == NULL)
        return "drivers";
    *slash = '\0';
    if (snprintf(dir, sizeof(dir), "%s/drivers", exe) < (int)sizeof(dir))
        return dir;
    return "drivers";
}

const struct host_chip *host_find_chip(const char *name)
{
    size_t i;

    if (name == NULL)
        return NULL;
    for (i = 0; i < sizeof(host_chips) / sizeof(host_chips[0]); i++) {
        if (strcmp(name, host_chips[i].name) == 0)
            return &host_chips[i];
    }
    return NULL;
}

static unsigned char *read_file(const char *path, size_t *out_len)
{
    FILE *f;
    long len;
    unsigned char *buf;

    f = fopen(path, "rb");
    if (f == NULL)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    len = ftell(f);
    if (len <= 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    buf = malloc((size_t)len);
    if (buf == NULL || fread(buf, 1, (size_t)len, f) != (size_t)len) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_len = (size_t)len;
    return buf;
}

static int load_firmware(struct host_chip_choice *choice, const char *fw_dir)
{
    char path[512];
    unsigned char *buf;
    size_t len = 0;
    int rc;

    if (choice->fw != NULL)
        return 0;
    if (snprintf(path, sizeof(path), "%s/%s", fw_dir, choice->chip->fw_file) >= (int)sizeof(path)) {
        fprintf(stderr, "host: firmware path too long\n");
        return -1;
    }
    buf = read_file(path, &len);
    if (buf == NULL) {
        fprintf(stderr, "host: cannot read firmware %s\n", path);
        return -1;
    }
    rc = lkpi_fw_register(choice->chip->fw_name, buf, len);
    if (rc != 0) {
        fprintf(stderr, "host: firmware registry rejected %s (rc=%d)\n", path, rc);
        free(buf);
        return -1;
    }
    choice->fw = buf;
    choice->fw_len = len;
    fprintf(stderr, "host: firmware %s (%zu bytes)\n", path, len);
    return 0;
}

static struct net_device *wait_for_wlan(void)
{
    unsigned int i;

    for (i = 0; i < 100u; i++) {
        struct net_device *dev = dev_get_by_name(&init_net, "wlan0");

        if (dev != NULL)
            return dev;
        (void)lkpi_os_delay(100u);
    }
    return NULL;
}

/*
 * Claim the radio and let the in-process USB driver registry probe it.  Probe
 * can trigger a USB 3 persona switch, where the probe returns without
 * registering the wiphy; the same loop the host bring-up uses then closes the
 * stale handle, waits for the device to enumerate again and retries.
 */
int host_radio_open(const struct host_chip *want, const char *fw_dir, struct radio *out)
{
    size_t start = 0, end = sizeof(host_chips) / sizeof(host_chips[0]);
    size_t ci;

    if (want != NULL) {
        start = (size_t)(want - host_chips);
        end = start + 1u;
    }
    for (ci = start; ci < end; ci++) {
        const struct host_chip *chip = &host_chips[ci];
        unsigned int attempt;

        for (attempt = 0; attempt < 4u; attempt++) {
            struct uwifi_libusb *usb = NULL;
            struct usb_interface *intf;
            struct usb_device *udev;
            struct net_device *dev;
            char why[256] = "";
            int rc;

            usb = uwifi_libusb_open(chip->vid, chip->pid, why, sizeof(why));
            if (usb == NULL) {
                fprintf(stderr, "host: %s: %s\n", chip->name, why);
                break;
            }
            host_choice[ci].chip = chip;
            if (load_firmware(&host_choice[ci], fw_dir) != 0) {
                uwifi_libusb_close(usb);
                break;
            }
            intf = uwifi_libusb_interface(usb);
            udev = intf->udev;
            if (udev != NULL)
                lkpi_usb_device_bind(udev, intf, udev->_hport);
            rc = lkpi_usb_probe_drivers(intf);
            fprintf(stderr, "host: %s probe attempt %u rc=%d\n", chip->name, attempt + 1u, rc);
            dev = rc == 0 ? wait_for_wlan() : NULL;
            if (dev != NULL) {
                out->usb = usb;
                out->intf = intf;
                out->dev = dev;
                return 0;
            }
            /*
			 * No registered netdev: either the mode switch reset the
			 * device or the probe failed.  Drop the driver binding
			 * before closing the handle so the next probe starts
			 * from the in-process driver model's disconnected state.
			 */
            lkpi_usb_disconnect_drivers(intf);
            uwifi_libusb_close(usb);
            (void)lkpi_os_delay(1500u);
        }
    }
    return -1;
}

int host_stack_init(const char *driver_dir)
{
    host_log_init();
    if (host_tick_start() != 0) {
        fprintf(stderr, "host: cannot start tick thread\n");
        return -1;
    }
    if (lkpi_os_init() != LKPI_OS_OK) {
        fprintf(stderr, "host: lkpi_os_init failed\n");
        return -1;
    }
    lkpi_core_init();
    lkpi_usb_force_sync_set(false);
    lkpi_module_init_run();
    if (driver_dir == NULL || driver_dir[0] == '\0')
        driver_dir = host_default_driver_dir();
    if (host_drivers_load(driver_dir) != 0)
        return -1;
    lkpi_usb_init();
    return 0;
}

void host_stack_report(void)
{
    fprintf(stderr, "host: stack initialised, usb_drivers=%u nl80211_family=%s\n", lkpi_usb_driver_count_get(),
            lkpi_genl_family_get("nl80211") != NULL ? "present" : "MISSING");
}

int host_read_psk_file(const char *path, char *out, size_t outsz)
{
    char buf[256];
    FILE *f;
    size_t n;
    size_t i;

    f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "host: cannot open PSK file %s: %s\n", path, strerror(errno));
        return -1;
    }
    n = fread(buf, 1, sizeof(buf), f);
    if (ferror(f)) {
        fprintf(stderr, "host: cannot read PSK file %s\n", path);
        fclose(f);
        return -1;
    }
    fclose(f);
    while (n > 0u && (buf[n - 1u] == '\n' || buf[n - 1u] == '\r'))
        n--;
    if (n == 0u || n >= outsz) {
        fprintf(stderr, "host: PSK file %s has an invalid length\n", path);
        return -1;
    }
    for (i = 0; i < n; i++) {
        if (buf[i] == '\n' || buf[i] == '\r' || buf[i] == '\0') {
            fprintf(stderr, "host: PSK file %s must contain one passphrase\n", path);
            return -1;
        }
    }
    memcpy(out, buf, n);
    out[n] = '\0';
    return 0;
}

int host_parse_bssid(const char *text, unsigned char out[6])
{
    unsigned int b[6];
    char tail;

    if (text == NULL)
        return -1;
    if (sscanf(text, "%2x:%2x:%2x:%2x:%2x:%2x%c", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &tail) != 6)
        return -1;
    for (unsigned int i = 0; i < 6u; i++)
        out[i] = (unsigned char)b[i];
    return 0;
}
