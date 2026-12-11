/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    stab_probe.h
 * @brief   The STAB arm's critical-section witness.
 *
 * STAB wraps osMemoryAlloc/osMemoryFree and records whether an allocator call
 * made from inside osCriticalEnter (os_crit_nest > 0) still had the FreeRTOS
 * port's critical nesting at zero.  That is the hole: vPortExitCritical()
 * restores the interrupt mask (PMR) when ullCriticalNesting hits zero, while
 * the outer osCriticalEnter() DAIF mask is invisible to the counter.  The DAIF
 * 1->0 transition is kept as a secondary counter; it also happens after the
 * fix (vPortEnterCritical clears DAIF) and is not the discriminator.
 *
 * This is observation only: it does not change the allocator, the pool, or the
 * data path.  The first hole events are kept in a small ring and printed from
 * task context by stab_flush(), never from the allocator itself.
 */
#ifndef WIFI_TPUT_STAB_PROBE_H
#define WIFI_TPUT_STAB_PROBE_H

#include <stdint.h>

/* cumulative; always defined so main.c links a non-STAB image */
extern volatile unsigned long g_stab_alloc_in_crit;
extern volatile unsigned long g_stab_free_in_crit;
extern volatile unsigned long g_stab_portnest0;
extern volatile unsigned long g_stab_portnest_ok;
extern volatile unsigned long g_stab_daif_open;
/* only the calls made from the skb pool's own wrappers (skb_hold.c) */
extern volatile unsigned long g_stab_pool_portnest0;
extern volatile unsigned long g_stab_pool_portnest_ok;
extern volatile unsigned int g_stab_pool_depth;

/* print the first hole events from task context (census/monitor) */
void stab_flush(void);

#endif /* WIFI_TPUT_STAB_PROBE_H */
