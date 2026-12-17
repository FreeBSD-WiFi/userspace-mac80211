/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    cpu_8189.c
 * @brief   RTL8189FTV CPU OPP setup shared by the station and AP throughput
 *          cases.
 *
 * The throughput profiles select CPU_OPP_TOP (WIFI_CPU_HZ); ask the firmware
 * for the profile clock before radio work and report all four numbers: the
 * boot OPP, the request, the firmware readback (the request, not the
 * delivery), and the PMCCNTR-measured clock.  A nonzero request the firmware
 * refuses, or a measured clock below the floor, fails the measurement arm.
 */

#include "wifi_8189.h"

#include <stdint.h>

#include "wifi_log.h"
#include "generic_timer.h"
#include "cpu_freq.h"

#ifndef WIFI_CPU_HZ
#define WIFI_CPU_HZ		0u
#endif
#ifndef WIFI_CPU_SPIN_MS
#define WIFI_CPU_SPIN_MS	50u
#endif
#ifndef WIFI_CPU_MIN_MHZ_X100
#define WIFI_CPU_MIN_MHZ_X100	150000u	/* 1.5 GHz, only for a nonzero request */
#endif

static int g_pmccntr_ok;

static inline uint64_t
read_pmccntr(void)
{
	uint64_t v;

	__asm__ volatile("mrs %0, pmccntr_el0" : "=r"(v));
	return v;
}

static void
pmccntr_init(void)
{
	uint64_t v = 0u;

	__asm__ volatile("mrs %0, pmcr_el0" : "=r"(v));
	v |= (1ull << 0) | (1ull << 2) | (1ull << 6);
	__asm__ volatile("msr pmcr_el0, %0" : : "r"(v));
	__asm__ volatile("msr pmcntenset_el0, %0" : : "r"(1ull << 31));
	__asm__ volatile("isb");
	__asm__ volatile("mrs %0, pmcr_el0" : "=r"(v));
	g_pmccntr_ok = ((v & 1ull) != 0ull) ? 1 : 0;
}

static uint32_t
spin_mhz_x100(uint32_t ms)
{
	uint64_t t0, want, c0, t1, c1, hz;

	if (!g_pmccntr_ok || gtimer_freq_get() == 0u)
		return 0u;
	t0 = gtimer_count_get();
	want = ((uint64_t)gtimer_freq_get() * ms) / 1000u;
	c0 = read_pmccntr();
	while ((gtimer_count_get() - t0) < want) {
	}
	t1 = gtimer_count_get();
	c1 = read_pmccntr();
	if (t1 == t0)
		return 0u;
	hz = ((c1 - c0) * (uint64_t)gtimer_freq_get()) / (t1 - t0);
	return (uint32_t)((hz * 100u) / 1000000u);
}

int
wifi_8189_cpu_setup(void)
{
	uint32_t boot_hz, readback_hz, mhz_x100;
	int probe, set_ret = -1, pass;

	pmccntr_init();
	probe = cpu_freq_probe();
	boot_hz = cpu_freq_get_hz();
	if (WIFI_CPU_HZ != 0u)
		set_ret = cpu_freq_set_hz(WIFI_CPU_HZ);
	readback_hz = cpu_freq_get_hz();
	mhz_x100 = spin_mhz_x100(WIFI_CPU_SPIN_MS);
	pass = readback_hz != 0u;
	if (WIFI_CPU_HZ != 0u &&
	    (set_ret != 0 || mhz_x100 < WIFI_CPU_MIN_MHZ_X100))
		pass = 0;
	WLOG_ALWAYS("wifi-tput: cpu boot_hz=%u req_hz=%u readback_hz=%u "
	    "mhz_x100=%u probe=%d set=%d pass=%d",
	    boot_hz, (unsigned)WIFI_CPU_HZ, readback_hz, mhz_x100,
	    probe, set_ret, pass);
	return pass ? 0 : -1;
}
