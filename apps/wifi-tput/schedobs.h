/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    schedobs.h
 * @brief   The F10 scheduler witness: which task the 100 Hz sampler saw while
 *          the throughput case was inside a detected stall.
 *
 * The stall tokens (usb_lost / usb_armed / hcd_no_td / device_nak ...) can say
 * whether an urb is armed and whether a completion arrived; they cannot say
 * whether the drain thread was scheduled at all.  The F10 L1 Linux boot showed
 * a userspace process starved for 7 s while the data plane kept flowing, so
 * "process not scheduled" and "endpoint has no completion" are different
 * first causes this line must separate.
 */
#ifndef WIFI_TPUT_SCHEDOBS_H
#define WIFI_TPUT_SCHEDOBS_H

#include <stdint.h>

#ifndef WIFI_SCHEDOBS
#define WIFI_SCHEDOBS	0
#endif

#if WIFI_SCHEDOBS
#define SCHEDOBS_SLOTS	12u

struct schedobs_row {
	const char	*name;
	uint32_t	n;
};

void schedobs_start(void);
void schedobs_stop(void);
/* copy up to max rows, return the number copied; other/total are the samples
 * that did not fit a slot and the samples taken in the window */
unsigned int schedobs_dump(struct schedobs_row *out, unsigned int max);
unsigned int schedobs_other_count(void);
unsigned int schedobs_total_count(void);
#endif /* WIFI_SCHEDOBS */

#endif /* WIFI_TPUT_SCHEDOBS_H */
