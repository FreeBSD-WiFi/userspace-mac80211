/* SPDX-License-Identifier: BSD-3-Clause */
#include <errno.h>
#include <stdint.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdlib.h>
#include <time.h>

#include "os/cmsis2/cmsis2.h"

/* the BSP DAIF census symbol; the seam census links against the weak
 * reference in ports/libusb/lkpi_usb_libusb.c */
volatile uint32_t os_crit_nest;

void
lkpi_printf(int level, const char *fmt, ...)
{
	(void)level; (void)fmt;
}

osMutexId_t osMutexNew(const void *attr)
{
	pthread_mutex_t *m = malloc(sizeof(*m));

	(void)attr;
	if (m == NULL || pthread_mutex_init(m, NULL) != 0) {
		free(m);
		return NULL;
	}
	return m;
}

void osMutexDelete(osMutexId_t id)
{
	pthread_mutex_t *m = id;

	if (m != NULL) {
		pthread_mutex_destroy(m);
		free(m);
	}
}

os_critical_state_t osCriticalEnter(void)
{
	return 0u;
}

void osCriticalExit(os_critical_state_t state)
{
	(void)state;
}

int osMutexAcquire(osMutexId_t id, uint32_t timeout)
{
	(void)timeout;
	return pthread_mutex_lock(id) == 0 ? 0 : -1;
}

int osMutexRelease(osMutexId_t id)
{
	return pthread_mutex_unlock(id) == 0 ? 0 : -1;
}

osSemaphoreId_t osSemaphoreNew(uint32_t max_count, uint32_t initial_count,
    const void *attr)
{
	sem_t *s = malloc(sizeof(*s));

	(void)attr;
	if (s == NULL || max_count == 0 || initial_count > max_count ||
	    sem_init(s, 0, initial_count) != 0) {
		free(s);
		return NULL;
	}
	return s;
}

void osSemaphoreDelete(osSemaphoreId_t id)
{
	sem_t *s = id;

	if (s != NULL) {
		sem_destroy(s);
		free(s);
	}
}

int osSemaphoreAcquire(osSemaphoreId_t id, uint32_t timeout)
{
	sem_t *s = id;
	struct timespec ts;

	if (timeout == 0)
		return sem_trywait(s) == 0 ? 0 : -1;
	if (timeout == osWaitForever)
		return sem_wait(s) == 0 ? 0 : -1;
	if (clock_gettime(CLOCK_REALTIME, &ts) != 0)
		return -1;
	ts.tv_sec += timeout / 1000;
	ts.tv_nsec += (long)(timeout % 1000) * 1000000L;
	if (ts.tv_nsec >= 1000000000L) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000L;
	}
	return sem_timedwait(s, &ts) == 0 ? 0 : -1;
}

int osSemaphoreRelease(osSemaphoreId_t id)
{
	return sem_post(id) == 0 ? 0 : -1;
}

void *
osMemoryAlloc(size_t size)
{
	return malloc(size);
}

void
osMemoryFree(void *p)
{
	free(p);
}
