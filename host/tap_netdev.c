/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * TAP presentation for the userspace mac80211 stack.
 *
 * The netdev half in ports/netdev/lkpinetif.c already separates EAPOL (for
 * the supplicant) from the data path and calls lkpinetif_deliver() with each
 * complete Ethernet frame.  This file makes that deliver write the frame to
 * the host's TAP device and runs the reverse path: Ethernet frames written by
 * the host network stack are read here and handed to lkpinetif_tx_frame(),
 * which enters mac80211's transmit path.
 *
 * The TAP interface is the kernel-visible face of the otherwise process-local
 * wlan0.  DHCP, ARP, IP and routing live in the normal host network stack;
 * this file is only the L2 bridge and the OS-independent reader/retry loop.
 * Opening and configuring the TAP device itself is in tap_linux.c or
 * tap_freebsd.c behind the tap_platform.h seam.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "lkpinetif_seam.h"
#include "tap_netdev.h"
#include "tap_platform.h"

#define TAP_READ_SIZE      65536
#define TAP_TX_YIELD_SPINS 8u
#define TAP_TX_RETRY_NSEC  50000L

static int g_tap_fd = -1;
static volatile int g_tap_running;
static int g_tap_started;
static pthread_t g_tap_thread;
static unsigned long g_tap_tx_frames;
static unsigned long g_tap_tx_retries;
static unsigned long g_tap_tx_drops;
static atomic_ulong g_tap_rx_errors;
static _Atomic uint64_t g_tap_tx_bytes;
static _Atomic uint64_t g_tap_rx_bytes;

int host_tap_open(const char *name, const uint8_t mac[6], char *actual, size_t actual_len)
{
    int fd;
    int rc;

    if (name == NULL || name[0] == '\0' || mac == NULL)
        return -1;
    if (g_tap_fd >= 0)
        return -1;
    fd = host_tap_platform_open(name, mac, actual, actual_len);
    if (fd < 0) {
        return -1;
    }
    rc = fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    if (rc < 0) {
        fprintf(stderr, "host: cannot make TAP nonblocking: %s\n", strerror(errno));
        host_tap_platform_close(fd);
        return -1;
    }
    g_tap_fd = fd;
    return 0;
}

static void *tap_reader(void *arg)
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

                atomic_fetch_add_explicit(&g_tap_tx_bytes, (uint64_t)n, memory_order_relaxed);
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
            } else if (n < 0 && errno != EAGAIN && errno != EINTR) {
                break;
            }
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
            break;
    }
    return NULL;
}

int host_tap_start(void)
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

void host_tap_stop(void)
{
    if (g_tap_started) {
        unsigned long rx_errors;

        g_tap_running = 0;
        (void)pthread_join(g_tap_thread, NULL);
        rx_errors = atomic_load_explicit(&g_tap_rx_errors, memory_order_relaxed);
        fprintf(stderr,
                "host: TAP tx frames=%lu backpressure_retries=%lu "
                "drops=%lu rx_errors=%lu\n",
                g_tap_tx_frames, g_tap_tx_retries, g_tap_tx_drops, rx_errors);
        g_tap_started = 0;
    }
    if (g_tap_fd >= 0) {
        host_tap_platform_close(g_tap_fd);
        g_tap_fd = -1;
    }
}

/*
 * Called by ports/netdev/lkpinetif.c from mac80211's receive path with a
 * complete Ethernet frame.  The TAP file descriptor is nonblocking, so a full
 * queue drops here instead of stalling the radio's receive worker.
 */
int lkpinetif_deliver(const uint8_t *frame, size_t len)
{
    ssize_t n;

    if (g_tap_fd < 0 || frame == NULL || len == 0u)
        return -1;
    n = write(g_tap_fd, frame, len);
    if (n != (ssize_t)len) {
        (void)atomic_fetch_add_explicit(&g_tap_rx_errors, 1, memory_order_relaxed);
        return -1;
    }
    atomic_fetch_add_explicit(&g_tap_rx_bytes, (uint64_t)len, memory_order_relaxed);
    return 0;
}

uint64_t host_tap_tx_bytes(void)
{
    return atomic_load_explicit(&g_tap_tx_bytes, memory_order_relaxed);
}

uint64_t host_tap_rx_bytes(void)
{
    return atomic_load_explicit(&g_tap_rx_bytes, memory_order_relaxed);
}
