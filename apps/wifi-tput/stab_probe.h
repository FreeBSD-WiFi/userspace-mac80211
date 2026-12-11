/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    stab_probe.h
 * @brief   The STAB arm's critical-section witness.
 *
 * STAB wraps osMemoryAlloc/osMemoryFree and checks the DAIF I bit before and
 * after the real call.  The pool's alloc/free entry points run inside
 * lkpi_spl_irqsave() (osCriticalEnter), but pvPortMalloc/vPortFree inside them
 * suspend and resume the scheduler; xTaskResumeAll calls taskEXIT_CRITICAL,
 * whose port exit clears the interrupt mask when the port's critical nesting
 * is zero.  That would open the outer section.  The counters are the board
 * observation of that window; the fix arm re-reads them and requires zero.
 *
 * This is observation only: it does not change the allocator, the pool, or the
 * data path.  The first events are kept in a small ring and printed from task
 * context by stab_flush(), never from the allocator itself.
 */
#ifndef WIFI_TPUT_STAB_PROBE_H
#define WIFI_TPUT_STAB_PROBE_H

#include <stdint.h>

/* cumulative; always defined so main.c links a non-STAB image */
extern volatile unsigned long g_stab_alloc_in_crit;
extern volatile unsigned long g_stab_free_in_crit;
extern volatile unsigned long g_stab_unmask;
extern volatile unsigned long g_stab_unmask_events;

/* print the first unmask events from task context (census/monitor) */
void stab_flush(void);

#endif /* WIFI_TPUT_STAB_PROBE_H */
