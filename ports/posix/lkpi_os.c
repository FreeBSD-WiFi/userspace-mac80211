/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * POSIX implementation of the first-party lkpi_os abstraction.
 *
 * The LinuxKPI layer and the host binaries, not the upstream wpa_supplicant
 * process, reach the operating system only through this surface.  It is
 * deliberately boring:
 * pthreads, POSIX semaphores, POSIX timers, a condvar message queue and an
 * auto-clearing event group.  Ticks are milliseconds.
 *
 * A zero timeout is a poll (never a one-tick wait), because LinuxKPI
 * workqueue queueing and trylock paths rely on an immediate answer.  Priorities
 * are stored for diagnostics but not forced onto the host scheduler, since an
 * unprivileged host process cannot acquire real-time priorities.
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lkpi_os.h"

/* ------------------------------------------------------------------ */
/* time helpers                                                        */
/* ------------------------------------------------------------------ */

static uint64_t now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void ms_to_abstime(uint32_t ms, struct timespec *ts)
{
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += (time_t)(ms / 1000u);
    ts->tv_nsec += (long)(ms % 1000u) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec++;
        ts->tv_nsec -= 1000000000L;
    }
}

/* ------------------------------------------------------------------ */
/* threads                                                             */
/* ------------------------------------------------------------------ */

struct lkpi_os_thread {
    pthread_t tid;
    lkpi_os_thread_fn_t func;
    void *arg;
    char name[32];
    lkpi_os_priority_t priority;
    uint32_t stack_size;
    volatile lkpi_os_thread_state_t state;
};

static _Thread_local struct lkpi_os_thread *tls_thread;
static struct lkpi_os_thread main_thread = {
    .name = "main",
    .state = LKPI_OS_THREAD_RUNNING,
    .priority = LKPI_OS_PRIORITY_NORMAL,
    .stack_size = 0,
};

/*
 * Threads that were not created through lkpi_os_thread_new() (the libusb event
 * thread, the Linux host's own pthreads) still need a stable task identity
 * when LinuxKPI asks for one: lkpi_current() keys its task table on this OSAL
 * thread id.  Give every such thread one TLS record instead of collapsing all
 * of them onto the main thread.
 */
static struct lkpi_os_thread *external_thread_id(void)
{
    struct lkpi_os_thread *t;

    if (tls_thread != NULL)
        return tls_thread;
    t = calloc(1, sizeof(*t));
    if (t == NULL)
        return NULL;
    t->tid = pthread_self();
    t->priority = LKPI_OS_PRIORITY_NORMAL;
    t->state = LKPI_OS_THREAD_RUNNING;
    (void)snprintf(t->name, sizeof(t->name), "pthread");
    tls_thread = t;
    return t;
}

static void *thread_trampoline(void *p)
{
    struct lkpi_os_thread *t = p;

    tls_thread = t;
    t->state = LKPI_OS_THREAD_RUNNING;
    t->func(t->arg);
    t->state = LKPI_OS_THREAD_TERMINATED;
    return NULL;
}

lkpi_os_status_t lkpi_os_init(void)
{
    return LKPI_OS_OK;
}

uint32_t lkpi_os_tick_count(void)
{
    return (uint32_t)now_ms();
}

lkpi_os_status_t lkpi_os_delay(uint32_t ticks)
{
    struct timespec ts;

    if (ticks == 0)
        ticks = 1;
    ts.tv_sec = ticks / 1000u;
    ts.tv_nsec = (long)(ticks % 1000u) * 1000000L;
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
        ;
    return LKPI_OS_OK;
}

lkpi_os_status_t lkpi_os_delay_us(uint32_t usec)
{
    struct timespec ts;

    if (usec == 0u)
        usec = 1u;
    ts.tv_sec = usec / 1000000u;
    ts.tv_nsec = (long)(usec % 1000000u) * 1000L;
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
        ;
    return LKPI_OS_OK;
}

lkpi_os_thread_t lkpi_os_thread_new(lkpi_os_thread_fn_t func, void *argument, const lkpi_os_thread_attr_t *attr)
{
    struct lkpi_os_thread *t;

    if (func == NULL)
        return NULL;
    t = calloc(1, sizeof(*t));
    if (t == NULL)
        return NULL;
    t->func = func;
    t->arg = argument;
    t->priority = attr != NULL ? attr->priority : LKPI_OS_PRIORITY_NORMAL;
    t->stack_size = attr != NULL ? attr->stack_size : 0u;
    t->state = LKPI_OS_THREAD_READY;
    if (attr != NULL && attr->name != NULL) {
        strncpy(t->name, attr->name, sizeof(t->name) - 1);
    } else {
        snprintf(t->name, sizeof(t->name), "uwifi-%p", (void *)t);
    }
    if (pthread_create(&t->tid, NULL, thread_trampoline, t) != 0) {
        free(t);
        return NULL;
    }
    return t;
}

lkpi_os_thread_t lkpi_os_thread_self(void)
{
    struct lkpi_os_thread *t = external_thread_id();

    return t != NULL ? t : &main_thread;
}

const char *lkpi_os_thread_name(lkpi_os_thread_t thread_id)
{
    if (thread_id == NULL)
        return NULL;
    return thread_id->name;
}

lkpi_os_thread_state_t lkpi_os_thread_state(lkpi_os_thread_t thread_id)
{
    if (thread_id == NULL)
        return LKPI_OS_THREAD_INACTIVE;
    return thread_id->state;
}

uint32_t lkpi_os_thread_stack_space(lkpi_os_thread_t thread_id)
{
    /*
	 * glibc does not expose the remaining stack of a live thread portably.
	 * The LinuxKPI consumer is a census line, so report the requested
	 * geometry as the budget rather than guessing an unsafe measurement.
	 */
    if (thread_id == NULL)
        return 0u;
    return thread_id->stack_size;
}

lkpi_os_status_t lkpi_os_thread_set_priority(lkpi_os_thread_t thread_id, lkpi_os_priority_t priority)
{
    if (thread_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    thread_id->priority = priority;
    /*
	 * A host process cannot normally take RT priorities.  Keep the logical
	 * priority for diagnostics; the kernel's CFS scheduler still provides
	 * the preemption the LinuxKPI needs.
	 */
    return LKPI_OS_OK;
}

lkpi_os_status_t lkpi_os_yield(void)
{
    sched_yield();
    return LKPI_OS_OK;
}

lkpi_os_status_t lkpi_os_thread_terminate(lkpi_os_thread_t thread_id)
{
    if (thread_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    if (thread_id == tls_thread) {
        thread_id->state = LKPI_OS_THREAD_TERMINATED;
        pthread_exit(NULL);
    }
    pthread_cancel(thread_id->tid);
    pthread_join(thread_id->tid, NULL);
    thread_id->state = LKPI_OS_THREAD_TERMINATED;
    return LKPI_OS_OK;
}

/* ------------------------------------------------------------------ */
/* mutexes                                                             */
/* ------------------------------------------------------------------ */

struct lkpi_os_mutex {
    pthread_mutex_t lock;
    pthread_t owner;
    int locked;
    int recursive;
    char name[32];
};

lkpi_os_mutex_t lkpi_os_mutex_new(const lkpi_os_mutex_attr_t *attr)
{
    struct lkpi_os_mutex *m;
    pthread_mutexattr_t ma;

    m = calloc(1, sizeof(*m));
    if (m == NULL)
        return NULL;
    pthread_mutexattr_init(&ma);
    if (attr != NULL && (attr->attr_bits & LKPI_OS_MUTEX_RECURSIVE) != 0) {
        m->recursive = 1;
        pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_RECURSIVE);
    }
    pthread_mutex_init(&m->lock, &ma);
    pthread_mutexattr_destroy(&ma);
    if (attr != NULL && attr->name != NULL)
        strncpy(m->name, attr->name, sizeof(m->name) - 1);
    return m;
}

lkpi_os_status_t lkpi_os_mutex_acquire(lkpi_os_mutex_t mutex_id, uint32_t timeout)
{
    int rc;

    if (mutex_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    if (timeout == LKPI_OS_WAIT_FOREVER) {
        rc = pthread_mutex_lock(&mutex_id->lock);
    } else if (timeout == 0u) {
        rc = pthread_mutex_trylock(&mutex_id->lock);
    } else {
        struct timespec ts;

        ms_to_abstime(timeout, &ts);
        rc = pthread_mutex_timedlock(&mutex_id->lock, &ts);
    }
    if (rc == 0) {
        if (!mutex_id->recursive || !mutex_id->locked) {
            mutex_id->owner = pthread_self();
            mutex_id->locked = 1;
        }
        return LKPI_OS_OK;
    }
    return (rc == ETIMEDOUT) ? LKPI_OS_ERROR_TIMEOUT : LKPI_OS_ERROR;
}

lkpi_os_status_t lkpi_os_mutex_release(lkpi_os_mutex_t mutex_id)
{
    if (mutex_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    mutex_id->locked = 0;
    pthread_mutex_unlock(&mutex_id->lock);
    return LKPI_OS_OK;
}

lkpi_os_status_t lkpi_os_mutex_delete(lkpi_os_mutex_t mutex_id)
{
    if (mutex_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    pthread_mutex_destroy(&mutex_id->lock);
    free(mutex_id);
    return LKPI_OS_OK;
}

lkpi_os_thread_t lkpi_os_mutex_owner(lkpi_os_mutex_t mutex_id)
{
    if (mutex_id == NULL || !mutex_id->locked)
        return NULL;
    if (tls_thread != NULL && pthread_equal(tls_thread->tid, mutex_id->owner))
        return tls_thread;
    return NULL;
}

/* ------------------------------------------------------------------ */
/* semaphores                                                          */
/* ------------------------------------------------------------------ */

struct lkpi_os_sem {
    sem_t sem;
    char name[32];
};

lkpi_os_sem_t lkpi_os_sem_new(uint32_t max_count, uint32_t initial_count, const lkpi_os_sem_attr_t *attr)
{
    struct lkpi_os_sem *s;

    (void)max_count;
    s = calloc(1, sizeof(*s));
    if (s == NULL)
        return NULL;
    if (sem_init(&s->sem, 0, initial_count) != 0) {
        free(s);
        return NULL;
    }
    if (attr != NULL && attr->name != NULL)
        strncpy(s->name, attr->name, sizeof(s->name) - 1);
    return s;
}

lkpi_os_status_t lkpi_os_sem_acquire(lkpi_os_sem_t semaphore_id, uint32_t timeout)
{
    int rc;

    if (semaphore_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    if (timeout == LKPI_OS_WAIT_FOREVER) {
        while (sem_wait(&semaphore_id->sem) != 0 && errno == EINTR)
            ;
        return LKPI_OS_OK;
    }
    if (timeout == 0u)
        return sem_trywait(&semaphore_id->sem) == 0 ? LKPI_OS_OK : LKPI_OS_ERROR_TIMEOUT;
    {
        struct timespec ts;

        ms_to_abstime(timeout, &ts);
        rc = sem_timedwait(&semaphore_id->sem, &ts);
    }
    if (rc == 0)
        return LKPI_OS_OK;
    return (errno == ETIMEDOUT) ? LKPI_OS_ERROR_TIMEOUT : LKPI_OS_ERROR;
}

lkpi_os_status_t lkpi_os_sem_release(lkpi_os_sem_t semaphore_id)
{
    if (semaphore_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    return sem_post(&semaphore_id->sem) == 0 ? LKPI_OS_OK : LKPI_OS_ERROR;
}

lkpi_os_status_t lkpi_os_sem_delete(lkpi_os_sem_t semaphore_id)
{
    if (semaphore_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    sem_destroy(&semaphore_id->sem);
    free(semaphore_id);
    return LKPI_OS_OK;
}

/* ------------------------------------------------------------------ */
/* timers                                                              */
/* ------------------------------------------------------------------ */

#ifndef __OpenBSD__
struct lkpi_os_timer {
    timer_t timer;
    lkpi_os_timer_fn_t func;
    void *arg;
    lkpi_os_timer_type_t type;
    char name[32];
};

static void timer_trampoline(union sigval sv)
{
    struct lkpi_os_timer *t = sv.sival_ptr;

    if (t != NULL && t->func != NULL)
        t->func(t->arg);
}

lkpi_os_timer_t lkpi_os_timer_new(lkpi_os_timer_fn_t func, lkpi_os_timer_type_t type, void *argument,
                                  const lkpi_os_timer_attr_t *attr)
{
    struct lkpi_os_timer *t;
    struct sigevent sev;

    if (func == NULL)
        return NULL;
    t = calloc(1, sizeof(*t));
    if (t == NULL)
        return NULL;
    t->func = func;
    t->arg = argument;
    t->type = type;
    memset(&sev, 0, sizeof(sev));
    sev.sigev_notify = SIGEV_THREAD;
    sev.sigev_notify_function = timer_trampoline;
    sev.sigev_value.sival_ptr = t;
    if (attr != NULL && attr->name != NULL)
        strncpy(t->name, attr->name, sizeof(t->name) - 1);
    if (timer_create(CLOCK_MONOTONIC, &sev, &t->timer) != 0) {
        free(t);
        return NULL;
    }
    return t;
}

lkpi_os_status_t lkpi_os_timer_start(lkpi_os_timer_t timer_id, uint32_t ticks)
{
    struct itimerspec its;

    if (timer_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    if (ticks == 0)
        ticks = 1;
    memset(&its, 0, sizeof(its));
    its.it_value.tv_sec = ticks / 1000u;
    its.it_value.tv_nsec = (long)(ticks % 1000u) * 1000000L;
    if (timer_id->type == LKPI_OS_TIMER_PERIODIC) {
        its.it_interval.tv_sec = its.it_value.tv_sec;
        its.it_interval.tv_nsec = its.it_value.tv_nsec;
    }
    return timer_settime(timer_id->timer, 0, &its, NULL) == 0 ? LKPI_OS_OK : LKPI_OS_ERROR;
}

lkpi_os_status_t lkpi_os_timer_stop(lkpi_os_timer_t timer_id)
{
    struct itimerspec its;

    if (timer_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    memset(&its, 0, sizeof(its));
    return timer_settime(timer_id->timer, 0, &its, NULL) == 0 ? LKPI_OS_OK : LKPI_OS_ERROR;
}

lkpi_os_status_t lkpi_os_timer_delete(lkpi_os_timer_t timer_id)
{
    if (timer_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    timer_delete(timer_id->timer);
    free(timer_id);
    return LKPI_OS_OK;
}

#endif /* !__OpenBSD__ */

/* ------------------------------------------------------------------ */
/* message queues                                                      */
/* ------------------------------------------------------------------ */

struct lkpi_os_queue {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    uint8_t *buf;
    uint32_t count;
    uint32_t size;
    uint32_t head;
    uint32_t tail;
    uint32_t used;
    char name[32];
};

lkpi_os_queue_t lkpi_os_queue_new(uint32_t msg_count, uint32_t msg_size, const lkpi_os_queue_attr_t *attr)
{
    struct lkpi_os_queue *q;

    if (msg_count == 0 || msg_size == 0)
        return NULL;
    q = calloc(1, sizeof(*q));
    if (q == NULL)
        return NULL;
    q->buf = calloc(msg_count, msg_size);
    if (q->buf == NULL) {
        free(q);
        return NULL;
    }
    q->count = msg_count;
    q->size = msg_size;
    pthread_mutex_init(&q->lock, NULL);
    pthread_cond_init(&q->cond, NULL);
    if (attr != NULL && attr->name != NULL)
        strncpy(q->name, attr->name, sizeof(q->name) - 1);
    return q;
}

lkpi_os_status_t lkpi_os_queue_put(lkpi_os_queue_t mq_id, const void *msg_ptr, uint8_t msg_prio, uint32_t timeout)
{
    struct lkpi_os_queue *q = mq_id;
    struct timespec ts;
    int rc = 0;

    (void)msg_prio;
    if (q == NULL || msg_ptr == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    pthread_mutex_lock(&q->lock);
    if (q->used == q->count && timeout == 0u) {
        pthread_mutex_unlock(&q->lock);
        return LKPI_OS_ERROR_TIMEOUT;
    }
    if (timeout != LKPI_OS_WAIT_FOREVER) {
        ms_to_abstime(timeout, &ts);
    }
    while (q->used == q->count) {
        if (timeout == LKPI_OS_WAIT_FOREVER) {
            rc = pthread_cond_wait(&q->cond, &q->lock);
        } else {
            rc = pthread_cond_timedwait(&q->cond, &q->lock, &ts);
        }
        if (rc == ETIMEDOUT) {
            pthread_mutex_unlock(&q->lock);
            return LKPI_OS_ERROR_TIMEOUT;
        }
    }
    memcpy(q->buf + (size_t)q->tail * q->size, msg_ptr, q->size);
    q->tail = (q->tail + 1) % q->count;
    q->used++;
    pthread_cond_signal(&q->cond);
    pthread_mutex_unlock(&q->lock);
    return LKPI_OS_OK;
}

lkpi_os_status_t lkpi_os_queue_get(lkpi_os_queue_t mq_id, void *msg_ptr, uint8_t *msg_prio, uint32_t timeout)
{
    struct lkpi_os_queue *q = mq_id;
    struct timespec ts;
    int rc = 0;

    (void)msg_prio;
    if (q == NULL || msg_ptr == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    pthread_mutex_lock(&q->lock);
    if (q->used == 0u && timeout == 0u) {
        pthread_mutex_unlock(&q->lock);
        return LKPI_OS_ERROR_TIMEOUT;
    }
    if (timeout != LKPI_OS_WAIT_FOREVER) {
        ms_to_abstime(timeout, &ts);
    }
    while (q->used == 0) {
        if (timeout == LKPI_OS_WAIT_FOREVER) {
            rc = pthread_cond_wait(&q->cond, &q->lock);
        } else {
            rc = pthread_cond_timedwait(&q->cond, &q->lock, &ts);
        }
        if (rc == ETIMEDOUT) {
            pthread_mutex_unlock(&q->lock);
            return LKPI_OS_ERROR_TIMEOUT;
        }
    }
    memcpy(msg_ptr, q->buf + (size_t)q->head * q->size, q->size);
    q->head = (q->head + 1) % q->count;
    q->used--;
    pthread_cond_signal(&q->cond);
    pthread_mutex_unlock(&q->lock);
    return LKPI_OS_OK;
}

uint32_t lkpi_os_queue_count(lkpi_os_queue_t mq_id)
{
    struct lkpi_os_queue *q = mq_id;
    uint32_t used;

    if (q == NULL)
        return 0;
    pthread_mutex_lock(&q->lock);
    used = q->used;
    pthread_mutex_unlock(&q->lock);
    return used;
}

lkpi_os_status_t lkpi_os_queue_delete(lkpi_os_queue_t mq_id)
{
    struct lkpi_os_queue *q = mq_id;

    if (q == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    pthread_cond_destroy(&q->cond);
    pthread_mutex_destroy(&q->lock);
    free(q->buf);
    free(q);
    return LKPI_OS_OK;
}

/* ------------------------------------------------------------------ */
/* event groups                                                        */
/* ------------------------------------------------------------------ */

struct lkpi_os_event {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    uint32_t bits;
};

lkpi_os_event_t lkpi_os_event_new(void)
{
    struct lkpi_os_event *e;

    e = calloc(1, sizeof(*e));
    if (e == NULL)
        return NULL;
    if (pthread_mutex_init(&e->lock, NULL) != 0) {
        free(e);
        return NULL;
    }
    if (pthread_cond_init(&e->cond, NULL) != 0) {
        pthread_mutex_destroy(&e->lock);
        free(e);
        return NULL;
    }
    return e;
}

lkpi_os_status_t lkpi_os_event_delete(lkpi_os_event_t event_id)
{
    if (event_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    pthread_cond_destroy(&event_id->cond);
    pthread_mutex_destroy(&event_id->lock);
    free(event_id);
    return LKPI_OS_OK;
}

lkpi_os_status_t lkpi_os_event_set(lkpi_os_event_t event_id, uint32_t bits)
{
    if (event_id == NULL)
        return LKPI_OS_ERROR_PARAMETER;
    pthread_mutex_lock(&event_id->lock);
    event_id->bits |= bits;
    pthread_cond_broadcast(&event_id->cond);
    pthread_mutex_unlock(&event_id->lock);
    return LKPI_OS_OK;
}

lkpi_os_status_t lkpi_os_event_wait(lkpi_os_event_t event_id, uint32_t bits, uint32_t timeout, uint32_t *out_bits)
{
    struct timespec ts;
    uint32_t ret;
    int rc = 0;

    if (out_bits != NULL)
        *out_bits = 0u;
    if (event_id == NULL || bits == 0u)
        return LKPI_OS_ERROR_PARAMETER;

    pthread_mutex_lock(&event_id->lock);
    if (timeout != LKPI_OS_WAIT_FOREVER && timeout != 0u)
        ms_to_abstime(timeout, &ts);
    for (;;) {
        ret = event_id->bits;
        if ((ret & bits) != 0u)
            break;
        if (timeout == 0u) {
            rc = ETIMEDOUT;
            break;
        }
        if (timeout == LKPI_OS_WAIT_FOREVER)
            rc = pthread_cond_wait(&event_id->cond, &event_id->lock);
        else
            rc = pthread_cond_timedwait(&event_id->cond, &event_id->lock, &ts);
        if (rc == ETIMEDOUT)
            break;
    }
    ret = event_id->bits;
    if (rc == 0 && (ret & bits) != 0u) {
        event_id->bits &= ~bits;
        if (out_bits != NULL)
            *out_bits = ret & bits;
    } else if (out_bits != NULL) {
        *out_bits = ret;
    }
    pthread_mutex_unlock(&event_id->lock);
    if (rc == ETIMEDOUT)
        return LKPI_OS_ERROR_TIMEOUT;
    if (rc != 0)
        return LKPI_OS_ERROR;
    return LKPI_OS_OK;
}

/* ------------------------------------------------------------------ */
/* project extensions                                                  */
/* ------------------------------------------------------------------ */

static pthread_mutex_t critical_lock;
static pthread_once_t critical_once = PTHREAD_ONCE_INIT;

static void critical_init(void)
{
    pthread_mutexattr_t ma;

    pthread_mutexattr_init(&ma);
    pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&critical_lock, &ma);
    pthread_mutexattr_destroy(&ma);
}

lkpi_os_critical_state_t lkpi_os_critical_enter(void)
{
    pthread_once(&critical_once, critical_init);
    pthread_mutex_lock(&critical_lock);
    return 0;
}

void lkpi_os_critical_exit(lkpi_os_critical_state_t state)
{
    (void)state;
    pthread_mutex_unlock(&critical_lock);
}

void *lkpi_os_alloc(size_t size)
{
    return malloc(size);
}

void lkpi_os_free(void *ptr)
{
    free(ptr);
}
