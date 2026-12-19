/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host variant of the NXP OSA face.  The API and handle macros are the ones
 * ports/hostap/include/fsl_os_abstraction.h states; the implementation in
 * host/osa_posix.c is pthreads instead of FreeRTOS.  The small FreeRTOS
 * surface the imported NXP files use directly is declared here as well so
 * those files compile without a FreeRTOS kernel.
 */
#ifndef FSL_OS_ABSTRACTION_H
#define FSL_OS_ABSTRACTION_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* NXP's os_freertos.c uses these directly (timeouts and critical sections),
 * supp_main.c uses the task handle and delete/yield calls. */
#ifndef configTICK_RATE_HZ
#define configTICK_RATE_HZ		1000U
#endif
#ifndef configMAX_PRIORITIES
#define configMAX_PRIORITIES		8
#endif
#ifndef portTICK_PERIOD_MS
#define portTICK_PERIOD_MS		1
#endif
#ifndef portMAX_DELAY
#define portMAX_DELAY			0xFFFFFFFFU
#endif

typedef uint32_t	TickType_t;
typedef int32_t		BaseType_t;
typedef uint32_t	UBaseType_t;
typedef void		*TaskHandle_t;

typedef struct {
	uint32_t	xOverflowCount;
	TickType_t	xTimeOnEntering;
} TimeOut_t;

#define pdFALSE		((BaseType_t)0)
#define pdTRUE		((BaseType_t)1)

TickType_t	xTaskGetTickCount(void);
void		vTaskSetTimeOutState(TimeOut_t *state);
TaskHandle_t	xTaskGetCurrentTaskHandle(void);
void		vTaskDelete(TaskHandle_t task);
void		portYIELD(void);
void		vPortEnterCritical(void);
void		vPortExitCritical(void);

/* The NXP entry asks the platform for its lwIP netif (net_get_*_interface);
 * the host half is in host/lwip_shim.c. */
#include "wm_net.h"

typedef enum {
	KOSA_StatusSuccess = 0,
	KOSA_StatusError = 1,
	KOSA_StatusTimeout = 2,
	KOSA_StatusIdle = 3,
	KOSA_StatusOther = 4,
} osa_status_t;

typedef void *osa_task_param_t;
typedef void (*osa_task_entry_t)(osa_task_param_t);

typedef void *osa_task_handle_t;
typedef void *osa_mutex_handle_t;
typedef void *osa_semaphore_handle_t;
typedef void *osa_event_handle_t;
typedef uint32_t osa_event_flags_t;

#define osaWaitForever_c	0xFFFFFFFFU

#define OSA_TASK_HANDLE_DEFINE(name)		void *name[1]
#define OSA_MUTEX_HANDLE_DEFINE(name)		void *name[1]
#define OSA_SEMAPHORE_HANDLE_DEFINE(name)	void *name[1]
#define OSA_EVENT_HANDLE_DEFINE(name)		void *name[1]

struct osa_task_def {
	osa_task_entry_t	entry;
	uint32_t		priority;
	uint32_t		stack_size;
	uint32_t		instances;
	uint32_t		use_float;
};

#define OSA_TASK_DEFINE(func, prio, inst, stacksz, fp)			\
	const struct osa_task_def func##_task_def = {			\
		(osa_task_entry_t)(func), (uint32_t)(prio),		\
		(uint32_t)(stacksz), (uint32_t)(inst), (uint32_t)(fp)	\
	}

#define OSA_TASK(def)			(&(def##_task_def))
#define PRIORITY_RTOS_TO_OSA(p)		((uint32_t)(p))

osa_status_t OSA_TaskCreate(osa_task_handle_t handle,
			    const struct osa_task_def *def,
			    osa_task_param_t arg);
void OSA_TaskYield(void);
void OSA_TimeDelay(uint32_t ms);
uint32_t OSA_TimeGetMsec(void);
uint32_t OSA_Rand(void);

void *OSA_MemoryAllocate(uint32_t size);
void OSA_MemoryFree(void *ptr);

osa_status_t OSA_MutexCreate(osa_mutex_handle_t handle);
osa_status_t OSA_MutexDestroy(osa_mutex_handle_t handle);
osa_status_t OSA_MutexLock(osa_mutex_handle_t handle, uint32_t timeout_ms);
osa_status_t OSA_MutexUnlock(osa_mutex_handle_t handle);

osa_status_t OSA_SemaphoreCreateBinary(osa_semaphore_handle_t handle);
osa_status_t OSA_SemaphoreDestroy(osa_semaphore_handle_t handle);
osa_status_t OSA_SemaphorePost(osa_semaphore_handle_t handle);
osa_status_t OSA_SemaphoreWait(osa_semaphore_handle_t handle,
			       uint32_t timeout_ms);

osa_status_t OSA_EventCreate(osa_event_handle_t handle, uint8_t auto_clear);
osa_status_t OSA_EventDestroy(osa_event_handle_t handle);
osa_status_t OSA_EventSet(osa_event_handle_t handle, osa_event_flags_t flags);
osa_status_t OSA_EventWait(osa_event_handle_t handle, osa_event_flags_t flags,
			   uint8_t wait_all, uint32_t timeout_ms,
			   osa_event_flags_t *out_flags);

#endif /* FSL_OS_ABSTRACTION_H */
