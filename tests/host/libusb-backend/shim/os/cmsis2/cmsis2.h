/* SPDX-License-Identifier: BSD-3-Clause */
/* Host-test CMSIS-RTOS2 subset: mutex/semaphore only. */
#ifndef _FAKE_CMSIS2_H_
#define _FAKE_CMSIS2_H_
#include <stdint.h>
#include <stddef.h>
typedef void *osMutexId_t;
typedef void *osSemaphoreId_t;
#define osWaitForever UINT32_MAX
/* The image's critical-section extension (BSP platform/os/cmsis2): the
 * backend uses it for the few-word re-arm/staging statistics.  The host harness
 * is single-threaded where those are touched, so the fake is a no-op. */
typedef uint32_t os_critical_state_t;
os_critical_state_t osCriticalEnter(void);
void osCriticalExit(os_critical_state_t state);
osMutexId_t osMutexNew(const void *attr);
void osMutexDelete(osMutexId_t id);
int osMutexAcquire(osMutexId_t id, uint32_t timeout);
int osMutexRelease(osMutexId_t id);
osSemaphoreId_t osSemaphoreNew(uint32_t max_count, uint32_t initial_count,
    const void *attr);
void osSemaphoreDelete(osSemaphoreId_t id);
int osSemaphoreAcquire(osSemaphoreId_t id, uint32_t timeout);
int osSemaphoreRelease(osSemaphoreId_t id);
void *osMemoryAlloc(size_t size);
void osMemoryFree(void *p);
#endif
