/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host backend for the NXP OSA surface and the handful of FreeRTOS calls the
 * imported wpa_supplicant-rtos files make directly.
 *
 * The NXP files are compiled unchanged: they call OSA_TaskCreate,
 * OSA_MutexLock, OSA_EventWait, xTaskGetTickCount, vTaskDelete and so on.  On
 * the board those are FreeRTOS/CMSIS objects; here they are pthread mutexes,
 * condition variables and threads.  A mbox is the only lwIP object the entry
 * uses and that lives in host/lwip_shim.c.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>
#include <unistd.h>

#ifdef __FreeBSD__
#include <pthread_np.h>
#endif

#include "fsl_os_abstraction.h"

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

static void
mono_ms(uint32_t *out)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	*out = (uint32_t)((uint64_t)ts.tv_sec * 1000u +
	    (uint64_t)ts.tv_nsec / 1000000u);
}

static void
ms_to_abstime(uint32_t ms, struct timespec *ts)
{
	clock_gettime(CLOCK_REALTIME, ts);
	ts->tv_sec += (time_t)(ms / 1000u);
	ts->tv_nsec += (long)(ms % 1000u) * 1000000L;
	if (ts->tv_nsec >= 1000000000L) {
		ts->tv_sec++;
		ts->tv_nsec -= 1000000000L;
	}
}

static void
sleep_ms(uint32_t ms)
{
	struct timespec ts;

	ts.tv_sec = (time_t)(ms / 1000u);
	ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
	while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
		;
}

static void **
osa_slot(void *handle)
{
	return (void **)handle;
}

/* ------------------------------------------------------------------ */
/* FreeRTOS surface used directly by the NXP files                     */
/* ------------------------------------------------------------------ */

static pthread_mutex_t host_crit;
static pthread_once_t host_crit_once = PTHREAD_ONCE_INIT;

static void
host_crit_init(void)
{
	pthread_mutexattr_t a;

	pthread_mutexattr_init(&a);
	pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(&host_crit, &a);
	pthread_mutexattr_destroy(&a);
}

void
vPortEnterCritical(void)
{
	pthread_once(&host_crit_once, host_crit_init);
	pthread_mutex_lock(&host_crit);
}

void
vPortExitCritical(void)
{
	pthread_once(&host_crit_once, host_crit_init);
	pthread_mutex_unlock(&host_crit);
}

TickType_t
xTaskGetTickCount(void)
{
	uint32_t now;

	mono_ms(&now);
	return (TickType_t)now;
}

void
vTaskSetTimeOutState(TimeOut_t *state)
{
	if (state == NULL)
		return;
	state->xOverflowCount = 0u;
	state->xTimeOnEntering = xTaskGetTickCount();
}

TaskHandle_t
xTaskGetCurrentTaskHandle(void)
{
	return (TaskHandle_t)(uintptr_t)pthread_self();
}

void
vTaskDelete(TaskHandle_t task)
{
	if (task == NULL ||
	    (TaskHandle_t)(uintptr_t)pthread_self() == task)
		pthread_exit(NULL);
	(void)pthread_cancel((pthread_t)(uintptr_t)task);
}

void
portYIELD(void)
{
	sched_yield();
}

/* ------------------------------------------------------------------ */
/* tasks                                                               */
/* ------------------------------------------------------------------ */

struct host_task {
	osa_task_entry_t	entry;
	void			*arg;
};

static void *
host_task_trampoline(void *arg)
{
	struct host_task *t = arg;

#ifdef __FreeBSD__
	pthread_set_name_np(pthread_self(), "wpa_supplicant");
#else
	(void)pthread_setname_np(pthread_self(), "wpa_supplicant");
#endif
	t->entry(t->arg);
	return NULL;
}

osa_status_t
OSA_TaskCreate(osa_task_handle_t handle, const struct osa_task_def *def,
	       osa_task_param_t arg)
{
	struct host_task *t;
	pthread_t tid;
	pthread_attr_t attr;
	int rc;

	if (handle == NULL || def == NULL || def->entry == NULL)
		return KOSA_StatusError;
	t = calloc(1, sizeof(*t));
	if (t == NULL)
		return KOSA_StatusError;
	t->entry = def->entry;
	t->arg = arg;
	/*
	 * The board's 32 KiB stack is a FreeRTOS budget.  A glibc thread also
	 * runs libc/crypto paths here, so leave the pthread default stack in
	 * place instead of asking for the board's smaller number.
	 */
	if (pthread_attr_init(&attr) != 0) {
		free(t);
		return KOSA_StatusError;
	}
	(void)pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	rc = pthread_create(&tid, &attr, host_task_trampoline, t);
	pthread_attr_destroy(&attr);
	if (rc != 0) {
		free(t);
		return KOSA_StatusError;
	}
	*osa_slot(handle) = t;
	return KOSA_StatusSuccess;
}

void
OSA_TaskYield(void)
{
	sched_yield();
}

void
OSA_TimeDelay(uint32_t ms)
{
	if (ms != 0u)
		sleep_ms(ms);
}

uint32_t
OSA_TimeGetMsec(void)
{
	uint32_t now;

	mono_ms(&now);
	return now;
}

uint32_t
OSA_Rand(void)
{
	uint32_t v;
	ssize_t n;

	n = getrandom(&v, sizeof(v), 0);
	if (n == (ssize_t)sizeof(v))
		return v;
	/* Falling back is not ideal for a supplicant nonce, but a host without
	 * getrandom still gets the association path rather than a crash. */
	{
		static uint32_t state;
		struct timespec ts;

		clock_gettime(CLOCK_MONOTONIC, &ts);
		state ^= (uint32_t)ts.tv_nsec ^ (uint32_t)getpid();
		state = state * 1664525u + 1013904223u;
		return state;
	}
}

/* ------------------------------------------------------------------ */
/* memory and mutexes                                                  */
/* ------------------------------------------------------------------ */

void *
OSA_MemoryAllocate(uint32_t size)
{
	if (size == 0u)
		return NULL;
	return malloc((size_t)size);
}

void
OSA_MemoryFree(void *ptr)
{
	free(ptr);
}

struct host_mutex {
	pthread_mutex_t	lock;
};

osa_status_t
OSA_MutexCreate(osa_mutex_handle_t handle)
{
	struct host_mutex *m;
	pthread_mutexattr_t attr;

	if (handle == NULL)
		return KOSA_StatusError;
	m = calloc(1, sizeof(*m));
	if (m == NULL)
		return KOSA_StatusError;
	pthread_mutexattr_init(&attr);
	pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
	if (pthread_mutex_init(&m->lock, &attr) != 0) {
		pthread_mutexattr_destroy(&attr);
		free(m);
		return KOSA_StatusError;
	}
	pthread_mutexattr_destroy(&attr);
	*osa_slot(handle) = m;
	return KOSA_StatusSuccess;
}

osa_status_t
OSA_MutexDestroy(osa_mutex_handle_t handle)
{
	void **slot = osa_slot(handle);
	struct host_mutex *m;

	if (slot == NULL || *slot == NULL)
		return KOSA_StatusError;
	m = *slot;
	pthread_mutex_destroy(&m->lock);
	free(m);
	*slot = NULL;
	return KOSA_StatusSuccess;
}

osa_status_t
OSA_MutexLock(osa_mutex_handle_t handle, uint32_t timeout_ms)
{
	void **slot = osa_slot(handle);
	struct host_mutex *m;
	int rc;

	if (slot == NULL || *slot == NULL)
		return KOSA_StatusError;
	m = *slot;
	if (timeout_ms == osaWaitForever_c) {
		rc = pthread_mutex_lock(&m->lock);
	} else if (timeout_ms == 0u) {
		rc = pthread_mutex_trylock(&m->lock);
	} else {
		struct timespec ts;

		ms_to_abstime(timeout_ms, &ts);
		rc = pthread_mutex_timedlock(&m->lock, &ts);
	}
	if (rc == 0)
		return KOSA_StatusSuccess;
	if (rc == ETIMEDOUT || (timeout_ms == 0u && rc == EBUSY))
		return KOSA_StatusTimeout;
	return KOSA_StatusError;
}

osa_status_t
OSA_MutexUnlock(osa_mutex_handle_t handle)
{
	void **slot = osa_slot(handle);
	struct host_mutex *m;

	if (slot == NULL || *slot == NULL)
		return KOSA_StatusError;
	m = *slot;
	return pthread_mutex_unlock(&m->lock) == 0 ?
	    KOSA_StatusSuccess : KOSA_StatusError;
}

/* ------------------------------------------------------------------ */
/* binary semaphores                                                   */
/* ------------------------------------------------------------------ */

struct host_sem {
	pthread_mutex_t	lock;
	pthread_cond_t	cond;
	unsigned int	count;
};

osa_status_t
OSA_SemaphoreCreateBinary(osa_semaphore_handle_t handle)
{
	struct host_sem *s;

	if (handle == NULL)
		return KOSA_StatusError;
	s = calloc(1, sizeof(*s));
	if (s == NULL)
		return KOSA_StatusError;
	if (pthread_mutex_init(&s->lock, NULL) != 0 ||
	    pthread_cond_init(&s->cond, NULL) != 0) {
		free(s);
		return KOSA_StatusError;
	}
	*osa_slot(handle) = s;
	return KOSA_StatusSuccess;
}

osa_status_t
OSA_SemaphoreDestroy(osa_semaphore_handle_t handle)
{
	void **slot = osa_slot(handle);
	struct host_sem *s;

	if (slot == NULL || *slot == NULL)
		return KOSA_StatusError;
	s = *slot;
	pthread_cond_destroy(&s->cond);
	pthread_mutex_destroy(&s->lock);
	free(s);
	*slot = NULL;
	return KOSA_StatusSuccess;
}

osa_status_t
OSA_SemaphorePost(osa_semaphore_handle_t handle)
{
	void **slot = osa_slot(handle);
	struct host_sem *s;

	if (slot == NULL || *slot == NULL)
		return KOSA_StatusError;
	s = *slot;
	pthread_mutex_lock(&s->lock);
	s->count = 1u;
	pthread_cond_signal(&s->cond);
	pthread_mutex_unlock(&s->lock);
	return KOSA_StatusSuccess;
}

osa_status_t
OSA_SemaphoreWait(osa_semaphore_handle_t handle, uint32_t timeout_ms)
{
	void **slot = osa_slot(handle);
	struct host_sem *s;
	struct timespec ts;
	int rc = 0;

	if (slot == NULL || *slot == NULL)
		return KOSA_StatusError;
	s = *slot;
	pthread_mutex_lock(&s->lock);
	if (timeout_ms != osaWaitForever_c)
		ms_to_abstime(timeout_ms, &ts);
	while (s->count == 0u) {
		if (timeout_ms == 0u) {
			rc = ETIMEDOUT;
			break;
		}
		if (timeout_ms == osaWaitForever_c)
			rc = pthread_cond_wait(&s->cond, &s->lock);
		else
			rc = pthread_cond_timedwait(&s->cond, &s->lock, &ts);
		if (rc == ETIMEDOUT)
			break;
	}
	if (s->count != 0u) {
		s->count = 0u;
		rc = 0;
	}
	pthread_mutex_unlock(&s->lock);
	if (rc == 0)
		return KOSA_StatusSuccess;
	if (rc == ETIMEDOUT)
		return KOSA_StatusTimeout;
	return KOSA_StatusError;
}

/* ------------------------------------------------------------------ */
/* event groups                                                        */
/* ------------------------------------------------------------------ */

struct host_event {
	pthread_mutex_t	lock;
	pthread_cond_t	cond;
	uint32_t	bits;
	int		auto_clear;
};

osa_status_t
OSA_EventCreate(osa_event_handle_t handle, uint8_t auto_clear)
{
	struct host_event *e;

	if (handle == NULL)
		return KOSA_StatusError;
	e = calloc(1, sizeof(*e));
	if (e == NULL)
		return KOSA_StatusError;
	if (pthread_mutex_init(&e->lock, NULL) != 0 ||
	    pthread_cond_init(&e->cond, NULL) != 0) {
		free(e);
		return KOSA_StatusError;
	}
	e->auto_clear = auto_clear ? 1 : 0;
	*osa_slot(handle) = e;
	return KOSA_StatusSuccess;
}

osa_status_t
OSA_EventDestroy(osa_event_handle_t handle)
{
	void **slot = osa_slot(handle);
	struct host_event *e;

	if (slot == NULL || *slot == NULL)
		return KOSA_StatusError;
	e = *slot;
	pthread_cond_destroy(&e->cond);
	pthread_mutex_destroy(&e->lock);
	free(e);
	*slot = NULL;
	return KOSA_StatusSuccess;
}

osa_status_t
OSA_EventSet(osa_event_handle_t handle, osa_event_flags_t flags)
{
	void **slot = osa_slot(handle);
	struct host_event *e;

	if (slot == NULL || *slot == NULL)
		return KOSA_StatusError;
	e = *slot;
	pthread_mutex_lock(&e->lock);
	e->bits |= flags;
	pthread_cond_broadcast(&e->cond);
	pthread_mutex_unlock(&e->lock);
	return KOSA_StatusSuccess;
}

osa_status_t
OSA_EventWait(osa_event_handle_t handle, osa_event_flags_t flags,
	      uint8_t wait_all, uint32_t timeout_ms,
	      osa_event_flags_t *out_flags)
{
	void **slot = osa_slot(handle);
	struct host_event *e;
	struct timespec ts;
	uint32_t ret;
	int rc = 0;

	if (out_flags != NULL)
		*out_flags = 0u;
	if (slot == NULL || *slot == NULL)
		return KOSA_StatusError;
	e = *slot;
	pthread_mutex_lock(&e->lock);
	if (timeout_ms != osaWaitForever_c)
		ms_to_abstime(timeout_ms, &ts);
	for (;;) {
		ret = e->bits;
		if (flags != 0u &&
		    (wait_all ? ((ret & flags) == flags) :
		     ((ret & flags) != 0u)))
			break;
		if (timeout_ms == 0u) {
			rc = ETIMEDOUT;
			break;
		}
		if (timeout_ms == osaWaitForever_c)
			rc = pthread_cond_wait(&e->cond, &e->lock);
		else
			rc = pthread_cond_timedwait(&e->cond, &e->lock, &ts);
		if (rc == ETIMEDOUT)
			break;
	}
	ret = e->bits;
	if (out_flags != NULL)
		*out_flags = ret;
	if (rc == 0 && (ret & flags) != 0u && e->auto_clear) {
		e->bits &= ~flags;
	}
	pthread_mutex_unlock(&e->lock);
	if (rc == ETIMEDOUT)
		return KOSA_StatusTimeout;
	if (rc != 0)
		return KOSA_StatusError;
	return KOSA_StatusSuccess;
}
