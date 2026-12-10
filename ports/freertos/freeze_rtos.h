/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    freeze_rtos.h
 * @brief   Read-only FreeRTOS state for the freeze probe.
 *
 * The probe runs from a raw priority 0x60 PPI and may not call any FreeRTOS
 * api call (it is above configMAX_API_CALL_INTERRUPT_PRIORITY, 0xd0).  These
 * accessors live in the port's hook TU, which already includes the kernel
 * headers; the probe TU stays free of FreeRTOS.h and the LinuxKPI headers it
 * would collide with.
 *
 * All three are plain reads of scheduler state.  g_freeze_tick_hb is advanced
 * by the tick hook itself, so it stops exactly when the tick line stops being
 * delivered.
 */
#ifndef FREEZE_RTOS_H
#define FREEZE_RTOS_H

#include <stdint.h>

extern volatile uint32_t g_freeze_tick_hb;

/* current task name (a static TCB string), or "?" before the first task */
const char *freeze_task_name(void);

/* xTaskGetSchedulerState() as this kernel defines it (task.h V11.3.1):
 * 0 suspended, 1 not started, 2 running.  The numeric values are NOT the
 * intuitive order - the first probe build printed "scheduler-suspended" for
 * every sample because it tested == 2; the tput-mon/witness lines were the
 * proof the scheduler was in fact running. */
int freeze_sched_state(void);

/* the interrupted context's FreeRTOS critical-section depth; the port's IRQ
 * entry does not modify ullCriticalNesting, so a probe taken inside an IRQ
 * still reads the task/ISR context's value */
uint64_t freeze_crit_nest(void);

#endif /* FREEZE_RTOS_H */
