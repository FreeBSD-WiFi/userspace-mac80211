/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Linux TAP setup: open /dev/net/tun, create an IFF_TAP/IFF_NO_PI interface,
 * set its Ethernet address and bring it up.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if_arp.h>
#include <linux/if_tun.h>
#include <linux/if.h>
#include <linux/sockios.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "tap_platform.h"

static int tap_set_mac(const char *name, const uint8_t mac[6])
{
    struct ifreq ifr;
    int fd;
    int rc;

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    memset(&ifr, 0, sizeof(ifr));
    (void)snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", name);
    ifr.ifr_hwaddr.sa_family = ARPHRD_ETHER;
    memcpy(ifr.ifr_hwaddr.sa_data, mac, 6);
    rc = ioctl(fd, SIOCSIFHWADDR, &ifr);
    close(fd);
    if (rc != 0) {
        fprintf(stderr, "host: cannot set %s MAC: %s\n", name, strerror(errno));
        return -1;
    }
    return 0;
}

static int tap_set_up(const char *name)
{
    struct ifreq ifr;
    int fd;
    int rc;

    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    memset(&ifr, 0, sizeof(ifr));
    (void)snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", name);
    rc = ioctl(fd, SIOCGIFFLAGS, &ifr);
    if (rc == 0) {
        ifr.ifr_flags |= IFF_UP;
        rc = ioctl(fd, SIOCSIFFLAGS, &ifr);
    }
    close(fd);
    if (rc != 0) {
        fprintf(stderr, "host: cannot bring %s up: %s\n", name, strerror(errno));
        return -1;
    }
    return 0;
}

int host_tap_platform_open(const char *name, const uint8_t mac[6], char *actual, size_t actual_len)
{
    struct ifreq ifr;
    int fd;
    int rc;

    fd = open("/dev/net/tun", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "host: open /dev/net/tun: %s\n", strerror(errno));
        return -1;
    }
    memset(&ifr, 0, sizeof(ifr));
    ifr.ifr_flags = IFF_TAP | IFF_NO_PI;
    (void)snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", name);
    rc = ioctl(fd, TUNSETIFF, &ifr);
    if (rc != 0) {
        fprintf(stderr, "host: TUNSETIFF(%s): %s\n", name, strerror(errno));
        close(fd);
        return -1;
    }
    if (actual != NULL && actual_len != 0u)
        (void)snprintf(actual, actual_len, "%s", ifr.ifr_name);
    if (tap_set_mac(ifr.ifr_name, mac) != 0 || tap_set_up(ifr.ifr_name) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

void host_tap_platform_close(int fd)
{
    close(fd);
}
