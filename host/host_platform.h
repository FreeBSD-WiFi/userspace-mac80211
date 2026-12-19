/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef WIFI_STACK_HOST_PLATFORM_H
#define WIFI_STACK_HOST_PLATFORM_H

/* Install the LinuxKPI log sink (stderr, filtered by WIFI_LOG_LEVEL). */
void	host_log_init(void);

/* Advance LinuxKPI's jiffies at 1 kHz from a POSIX high-resolution timer. */
int	host_tick_start(void);

/* Monotonic counters used by the LinuxKPI USB transport census. */
unsigned long	host_ticks_now(void);
unsigned int	host_ticks_per_sec(void);

#endif
