/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * First-party POSIX OS abstraction used by the LinuxKPI layer and the host
 * binaries.  The station wpa_supplicant and wpa_cli processes use upstream
 * wpa_supplicant's own POSIX layer instead.
 *
 * This is the only OS surface the host build reaches: threads, mutexes,
 * semaphores, timers, message queues, event groups, critical sections and
 * heap allocation over pthreads/semaphores/timers.  Ticks are milliseconds.
 *
 * A zero timeout is a poll (never a one-tick wait) because LinuxKPI
 * workqueue queueing and trylock paths rely on an immediate answer.  Logical
 * priorities are stored for diagnostics but not forced onto the host
 * scheduler: an unprivileged host process cannot acquire real-time priorities.
 */
#ifndef LKPI_OS_H
#define LKPI_OS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LKPI_OS_OK = 0,
    LKPI_OS_ERROR = 1,
    LKPI_OS_ERROR_TIMEOUT = 2,
    LKPI_OS_ERROR_RESOURCE = 3,
    LKPI_OS_ERROR_PARAMETER = 4,
    LKPI_OS_ERROR_NO_MEMORY = 5,
    LKPI_OS_ERROR_ISR = 6,
    LKPI_OS_ERROR_ISR_RECURSIVE = 7,
    LKPI_OS_ERROR_PRIORITY = 8,
    LKPI_OS_ERROR_NO_MEMORY2 = 9,
    LKPI_OS_ERROR_UNSUPPORTED = 10,
} lkpi_os_status_t;

typedef enum {
    LKPI_OS_THREAD_INACTIVE = 0,
    LKPI_OS_THREAD_READY = 1,
    LKPI_OS_THREAD_RUNNING = 2,
    LKPI_OS_THREAD_BLOCKED = 3,
    LKPI_OS_THREAD_TERMINATED = 4,
    LKPI_OS_THREAD_ERROR = 5,
} lkpi_os_thread_state_t;

typedef enum {
    LKPI_OS_PRIORITY_NONE = 0,
    LKPI_OS_PRIORITY_IDLE = 1,
    LKPI_OS_PRIORITY_LOW = 8,
    LKPI_OS_PRIORITY_BELOW_NORMAL = 16,
    LKPI_OS_PRIORITY_NORMAL = 24,
    LKPI_OS_PRIORITY_ABOVE_NORMAL = 32,
    LKPI_OS_PRIORITY_HIGH = 40,
    LKPI_OS_PRIORITY_REALTIME = 48,
} lkpi_os_priority_t;

typedef enum {
    LKPI_OS_TIMER_ONCE = 0,
    LKPI_OS_TIMER_PERIODIC = 1,
} lkpi_os_timer_type_t;

struct lkpi_os_thread;
struct lkpi_os_mutex;
struct lkpi_os_sem;
struct lkpi_os_timer;
struct lkpi_os_queue;
struct lkpi_os_event;

typedef struct lkpi_os_thread *lkpi_os_thread_t;
typedef struct lkpi_os_mutex *lkpi_os_mutex_t;
typedef struct lkpi_os_sem *lkpi_os_sem_t;
typedef struct lkpi_os_timer *lkpi_os_timer_t;
typedef struct lkpi_os_queue *lkpi_os_queue_t;
typedef struct lkpi_os_event *lkpi_os_event_t;

typedef void (*lkpi_os_thread_fn_t)(void *argument);
typedef void (*lkpi_os_timer_fn_t)(void *argument);

typedef struct {
    const char *name;
    uint32_t attr_bits;
    uint32_t stack_size;
    lkpi_os_priority_t priority;
} lkpi_os_thread_attr_t;

typedef struct {
    const char *name;
    uint32_t attr_bits;
} lkpi_os_mutex_attr_t;

typedef struct {
    const char *name;
    uint32_t attr_bits;
} lkpi_os_sem_attr_t;

typedef struct {
    const char *name;
    uint32_t attr_bits;
} lkpi_os_timer_attr_t;

typedef struct {
    const char *name;
    uint32_t attr_bits;
} lkpi_os_queue_attr_t;

#define LKPI_OS_WAIT_FOREVER       0xFFFFFFFFu

#define LKPI_OS_MUTEX_RECURSIVE    0x00000001u
#define LKPI_OS_MUTEX_PRIO_INHERIT 0x00000002u
#define LKPI_OS_MUTEX_ROBUST       0x00000008u

/* Kernel surface. */
lkpi_os_status_t lkpi_os_init(void);
uint32_t lkpi_os_tick_count(void);
lkpi_os_status_t lkpi_os_delay(uint32_t ticks);
lkpi_os_status_t lkpi_os_delay_us(uint32_t usec);

/* Threads. */
lkpi_os_thread_t lkpi_os_thread_new(lkpi_os_thread_fn_t func, void *argument, const lkpi_os_thread_attr_t *attr);
lkpi_os_thread_t lkpi_os_thread_self(void);
const char *lkpi_os_thread_name(lkpi_os_thread_t thread_id);
lkpi_os_thread_state_t lkpi_os_thread_state(lkpi_os_thread_t thread_id);
uint32_t lkpi_os_thread_stack_space(lkpi_os_thread_t thread_id);
lkpi_os_status_t lkpi_os_thread_set_priority(lkpi_os_thread_t thread_id, lkpi_os_priority_t priority);
lkpi_os_status_t lkpi_os_yield(void);
lkpi_os_status_t lkpi_os_thread_terminate(lkpi_os_thread_t thread_id);

/* Mutexes. */
lkpi_os_mutex_t lkpi_os_mutex_new(const lkpi_os_mutex_attr_t *attr);
lkpi_os_status_t lkpi_os_mutex_acquire(lkpi_os_mutex_t mutex_id, uint32_t timeout);
lkpi_os_status_t lkpi_os_mutex_release(lkpi_os_mutex_t mutex_id);
lkpi_os_status_t lkpi_os_mutex_delete(lkpi_os_mutex_t mutex_id);
lkpi_os_thread_t lkpi_os_mutex_owner(lkpi_os_mutex_t mutex_id);

/* Semaphores. */
lkpi_os_sem_t lkpi_os_sem_new(uint32_t max_count, uint32_t initial_count, const lkpi_os_sem_attr_t *attr);
lkpi_os_status_t lkpi_os_sem_acquire(lkpi_os_sem_t sem_id, uint32_t timeout);
lkpi_os_status_t lkpi_os_sem_release(lkpi_os_sem_t sem_id);
lkpi_os_status_t lkpi_os_sem_delete(lkpi_os_sem_t sem_id);

/* Timers. */
lkpi_os_timer_t lkpi_os_timer_new(lkpi_os_timer_fn_t func, lkpi_os_timer_type_t type, void *argument,
                                  const lkpi_os_timer_attr_t *attr);
lkpi_os_status_t lkpi_os_timer_start(lkpi_os_timer_t timer_id, uint32_t ticks);
lkpi_os_status_t lkpi_os_timer_stop(lkpi_os_timer_t timer_id);
lkpi_os_status_t lkpi_os_timer_delete(lkpi_os_timer_t timer_id);

/* Message queues. */
lkpi_os_queue_t lkpi_os_queue_new(uint32_t msg_count, uint32_t msg_size, const lkpi_os_queue_attr_t *attr);
lkpi_os_status_t lkpi_os_queue_put(lkpi_os_queue_t queue_id, const void *msg_ptr, uint8_t msg_prio, uint32_t timeout);
lkpi_os_status_t lkpi_os_queue_get(lkpi_os_queue_t queue_id, void *msg_ptr, uint8_t *msg_prio, uint32_t timeout);
uint32_t lkpi_os_queue_count(lkpi_os_queue_t queue_id);
lkpi_os_status_t lkpi_os_queue_delete(lkpi_os_queue_t queue_id);

/*
 * Event groups.  wait() waits for any of the requested bits, consumes the
 * matched bits on success, and returns the bits it observed in *out_bits.
 */
lkpi_os_event_t lkpi_os_event_new(void);
lkpi_os_status_t lkpi_os_event_delete(lkpi_os_event_t event_id);
lkpi_os_status_t lkpi_os_event_set(lkpi_os_event_t event_id, uint32_t bits);
lkpi_os_status_t lkpi_os_event_wait(lkpi_os_event_t event_id, uint32_t bits, uint32_t timeout, uint32_t *out_bits);

/* Critical sections and heap. */
typedef uint32_t lkpi_os_critical_state_t;
lkpi_os_critical_state_t lkpi_os_critical_enter(void);
void lkpi_os_critical_exit(lkpi_os_critical_state_t state);
void *lkpi_os_alloc(size_t size);
void lkpi_os_free(void *ptr);

#ifdef __cplusplus
}
#endif

#endif /* LKPI_OS_H */
