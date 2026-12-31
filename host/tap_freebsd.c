/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * FreeBSD TAP setup.  Opening /dev/tap clones the lowest unused tap device;
 * the interface is renamed to the requested name, marked transient so it is
 * destroyed when this process closes it, given the radio's Ethernet address
 * and brought up.  The control device carries raw Ethernet frames with no
 * pseudo-header, matching the Linux IFF_NO_PI path.
 */
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/if_tap.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#include <sys/types.h>
#include <unistd.h>

#include "tap_platform.h"

static int tap_set_name(const char *old_name, const char *new_name)
{
    struct ifreq ifr;
    char name[IFNAMSIZ];
    int fd;
    int rc;

    if (strlen(new_name) >= sizeof(name)) {
        fprintf(stderr, "host: TAP name '%s' is too long\n", new_name);
        return -1;
    }
    if (strcmp(old_name, new_name) == 0)
        return 0;
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    memset(&ifr, 0, sizeof(ifr));
    (void)snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", old_name);
    /*
	 * FreeBSD's SIOCSIFNAME reads the new name through ifr_data.  The
	 * kernel consumes it before the ioctl returns, so the stack copy is
	 * sufficient.
	 */
    (void)snprintf(name, sizeof(name), "%s", new_name);
    ifr.ifr_data = name;
    rc = ioctl(fd, SIOCSIFNAME, &ifr);
    close(fd);
    if (rc != 0) {
        fprintf(stderr, "host: cannot rename %s to %s: %s\n", old_name, new_name, strerror(errno));
        return -1;
    }
    return 0;
}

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
    /*
	 * FreeBSD's SIOCSIFLLADDR takes the link-level address in ifr_addr:
	 * sa_data is the Ethernet address and sa_len is its length.
	 */
    ifr.ifr_addr.sa_len = 6;
    memcpy(ifr.ifr_addr.sa_data, mac, 6);
    rc = ioctl(fd, SIOCSIFLLADDR, &ifr);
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
    int transient = 1;
    int rc;

    if (name == NULL || name[0] == '\0' || mac == NULL)
        return -1;
    fd = open("/dev/tap", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "host: open /dev/tap: %s\n", strerror(errno));
        return -1;
    }
    /*
	 * The clone has a generated tapN name.  Read it back from the control
	 * device, then rename it to the caller's name.  A transient tap is
	 * destroyed on the last close; this mirrors the Linux TAP lifetime,
	 * which exists only while the process holds it.
	 */
    memset(&ifr, 0, sizeof(ifr));
    if (ioctl(fd, TAPGIFNAME, &ifr) != 0) {
        fprintf(stderr, "host: TAPGIFNAME: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    if (ioctl(fd, TAPSTRANSIENT, &transient) != 0) {
        fprintf(stderr, "host: TAPSTRANSIENT: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    if (tap_set_name(ifr.ifr_name, name) != 0) {
        close(fd);
        return -1;
    }
    if (actual != NULL && actual_len != 0u)
        (void)snprintf(actual, actual_len, "%s", name);
    rc = tap_set_mac(name, mac);
    if (rc == 0)
        rc = tap_set_up(name);
    if (rc != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

void host_tap_platform_close(int fd)
{
    close(fd);
}
