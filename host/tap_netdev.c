/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * TAP presentation for the userspace mac80211 stack.
 *
 * The netdev half in ports/netdev/lkpinetif.c already separates EAPOL (for
 * the supplicant) from the data path and calls lkpinetif_deliver() with each
 * complete Ethernet frame.  This file makes that deliver write the frame to a
 * Linux TAP device and runs the reverse path: Ethernet frames written by the
 * Linux network stack are read here and handed to lkpinetif_tx_frame(), which
 * enters mac80211's transmit path.
 *
 * The TAP interface is the kernel-visible face of the otherwise process-local
 * wlan0.  DHCP, ARP, IP and routing live in the normal Linux network stack;
 * this file is only the L2 bridge.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if_arp.h>
#include <linux/if_tun.h>
#include <linux/if.h>
#include <linux/sockios.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "lkpinetif_seam.h"
#include "tap_netdev.h"

#define TAP_READ_SIZE	65536
#define TAP_TX_YIELD_SPINS	8u
#define TAP_TX_RETRY_NSEC	50000L

static int g_tap_fd = -1;
static volatile int g_tap_running;
static int g_tap_started;
static pthread_t g_tap_thread;
static unsigned long g_tap_tx_frames;
static unsigned long g_tap_tx_retries;
static unsigned long g_tap_tx_drops;
static atomic_ulong g_tap_rx_errors;

static int
tap_set_mac(const char *name, const uint8_t mac[6])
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
		fprintf(stderr, "host: cannot set %s MAC: %s\n", name,
		    strerror(errno));
		return -1;
	}
	return 0;
}

static int
tap_set_up(const char *name)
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
		fprintf(stderr, "host: cannot bring %s up: %s\n", name,
		    strerror(errno));
		return -1;
	}
	return 0;
}

int
host_tap_open(const char *name, const uint8_t mac[6], char *actual,
    size_t actual_len)
{
	struct ifreq ifr;
	int fd;
	int rc;

	if (name == NULL || name[0] == '\0' || mac == NULL)
		return -1;
	if (g_tap_fd >= 0)
		return -1;
	fd = open("/dev/net/tun", O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "host: open /dev/net/tun: %s\n",
		    strerror(errno));
		return -1;
	}
	memset(&ifr, 0, sizeof(ifr));
	ifr.ifr_flags = IFF_TAP | IFF_NO_PI;
	(void)snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", name);
	rc = ioctl(fd, TUNSETIFF, &ifr);
	if (rc != 0) {
		fprintf(stderr, "host: TUNSETIFF(%s): %s\n", name,
		    strerror(errno));
		close(fd);
		return -1;
	}
	if (actual != NULL && actual_len != 0u)
		(void)snprintf(actual, actual_len, "%s", ifr.ifr_name);
	if (tap_set_mac(ifr.ifr_name, mac) != 0 ||
	    tap_set_up(ifr.ifr_name) != 0) {
		close(fd);
		return -1;
	}
	rc = fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
	if (rc < 0) {
		fprintf(stderr, "host: cannot make TAP nonblocking: %s\n",
		    strerror(errno));
		close(fd);
		return -1;
	}
	g_tap_fd = fd;
	return 0;
}

static void *
tap_reader(void *arg)
{
	unsigned char frame[TAP_READ_SIZE];
	struct pollfd pfd;

	(void)arg;
	pfd.fd = g_tap_fd;
	pfd.events = POLLIN;
	while (g_tap_running) {
		int pr;

		pr = poll(&pfd, 1, 100);
		if (pr < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (pr == 0)
			continue;
		if (pfd.revents & POLLIN) {
			ssize_t n;

			n = read(g_tap_fd, frame, sizeof(frame));
			if (n > 0) {
				int rc;
				unsigned int spins = 0;

				/*
				 * lkpinetif_tx_frame() returns -ENOMEM without
				 * consuming the frame when the shared skb pool is
				 * empty.  Treat that as backpressure: keep this
				 * frame and retry instead of dropping it, and
				 * stop reading the TAP while the stack drains.
				 * Yield first for completions that free a slot
				 * immediately, then poll at a bounded interval.
				 * This is the single TAP reader, so pausing here
				 * preserves frame order.
				 */
				for (;;) {
					rc = lkpinetif_tx_frame(frame, (size_t)n);
					if (rc != -ENOMEM)
						break;
					if (!g_tap_running) {
						rc = -ENOMEM;
						break;
					}
					g_tap_tx_retries++;
					if (spins++ < TAP_TX_YIELD_SPINS) {
						(void)sched_yield();
					} else {
						const struct timespec ts = {
							.tv_sec = 0,
							.tv_nsec = TAP_TX_RETRY_NSEC,
						};

						(void)nanosleep(&ts, NULL);
					}
				}
				if (rc == 0)
					g_tap_tx_frames++;
				else if (g_tap_running)
					g_tap_tx_drops++;
			} else if (n < 0 && errno != EAGAIN &&
			    errno != EINTR) {
				break;
			}
		}
		if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
			break;
	}
	return NULL;
}

int
host_tap_start(void)
{
	if (g_tap_fd < 0 || g_tap_started)
		return -1;
	g_tap_tx_frames = 0;
	g_tap_tx_retries = 0;
	g_tap_tx_drops = 0;
	atomic_store_explicit(&g_tap_rx_errors, 0, memory_order_relaxed);
	g_tap_running = 1;
	if (pthread_create(&g_tap_thread, NULL, tap_reader, NULL) != 0) {
		g_tap_running = 0;
		return -1;
	}
	g_tap_started = 1;
	return 0;
}

void
host_tap_stop(void)
{
	if (g_tap_started) {
		unsigned long rx_errors;

		g_tap_running = 0;
		(void)pthread_join(g_tap_thread, NULL);
		rx_errors = atomic_load_explicit(&g_tap_rx_errors,
		    memory_order_relaxed);
		fprintf(stderr, "host: TAP tx frames=%lu backpressure_retries=%lu "
		    "drops=%lu rx_errors=%lu\n", g_tap_tx_frames,
		    g_tap_tx_retries, g_tap_tx_drops, rx_errors);
		g_tap_started = 0;
	}
	if (g_tap_fd >= 0) {
		close(g_tap_fd);
		g_tap_fd = -1;
	}
}

/*
 * Called by ports/netdev/lkpinetif.c from mac80211's receive path with a
 * complete Ethernet frame.  The TAP file descriptor is nonblocking, so a full
 * queue drops here instead of stalling the radio's receive worker.
 */
int
lkpinetif_deliver(const uint8_t *frame, size_t len)
{
	ssize_t n;

	if (g_tap_fd < 0 || frame == NULL || len == 0u)
		return -1;
	n = write(g_tap_fd, frame, len);
	if (n != (ssize_t)len) {
		(void)atomic_fetch_add_explicit(&g_tap_rx_errors, 1,
		    memory_order_relaxed);
		return -1;
	}
	return 0;
}
