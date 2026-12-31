/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * The Linux host's platform half: the log sink the LinuxKPI formats into, the
 * 1 kHz jiffies tick, and the monotonic clock the USB transport census reads.
 *
 * A userspace process has no kernel tick interrupt, so this file provides the
 * 1 kHz tick with a dedicated pthread and an absolute CLOCK_MONOTONIC sleep.
 * Time is kept in real milliseconds and missed ticks are caught up, because a
 * scan timeout is a jiffies comparison.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "linuxkpi_core.h"
#include "linuxkpi_impl.h"
#include "host_platform.h"

static int g_log_level = (int)ULOG_INFO_LEVEL;
static int g_log_level_set;

static void host_log_sink(ulog_level_t level, const char *line)
{
    if (!g_log_level_set) {
        const char *v = getenv("WIFI_LOG_LEVEL");

        if (v != NULL && v[0] != '\0')
            g_log_level = atoi(v);
        g_log_level_set = 1;
    }
    if ((int)level < g_log_level)
        return;
    fputs(line, stderr);
}

void host_log_init(void)
{
    lkpi_log_sink_register(host_log_sink);
}

static uint64_t now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void *host_tick_thread(void *arg)
{
    struct timespec next;
    uint64_t next_ns, last_ns, now;

    (void)arg;

    last_ns = now_ns();
    next_ns = last_ns + 1000000ull;
    clock_gettime(CLOCK_MONOTONIC, &next);
    for (;;) {
        next.tv_nsec += 1000000L;
        while (next.tv_nsec >= 1000000000L) {
            next.tv_sec++;
            next.tv_nsec -= 1000000000L;
        }
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL) == EINTR)
            ;

        now = now_ns();
        /*
		 * Advance one jiffy per elapsed millisecond, capped so a host
		 * pause (debugger, VM suspend) does not run the clock for
		 * minutes in a burst while the LinuxKPI is idle.
		 */
        while (last_ns + 1000000ull <= now) {
            lkpi_tick_advance();
            last_ns += 1000000ull;
            if (now - last_ns > 1000000000ull) {
                last_ns = now;
                break;
            }
        }
    }
    return NULL;
}

int host_tick_start(void)
{
    pthread_t tid;

    if (pthread_create(&tid, NULL, host_tick_thread, NULL) != 0)
        return -1;
    pthread_detach(tid);
    return 0;
}

unsigned long host_ticks_now(void)
{
    return (unsigned long)now_ns();
}

unsigned int host_ticks_per_sec(void)
{
    return 1000000000u;
}
