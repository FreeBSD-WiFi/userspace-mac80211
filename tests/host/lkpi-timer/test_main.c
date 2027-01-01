/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * OSAL timer regression.
 *
 * The wireless stack arms a one-shot timer from inside its own callback
 * (mac80211's throughput LED trigger and the LED blink timer both do this) and
 * stops and frees per-TID aggregation timers while they may be in flight.  A
 * timer implementation that loses an expiry, or whose delete-sync returns
 * before the callback, breaks those paths without needing a radio to observe.
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lkpi_os.h"

static uint64_t now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int wait_sem(lkpi_os_sem_t sem, uint32_t timeout_ms)
{
    return lkpi_os_sem_acquire(sem, timeout_ms) == LKPI_OS_OK;
}

/*
 * The tests below need a callback to reach the timer.  Keep the state in
 * file-scope storage: the OSAL timer callback signature carries only one
 * opaque argument, and a small fixture per test is clearer than casting
 * function pointers.
 */

static atomic_int g_fired;
static lkpi_os_sem_t g_done;
static lkpi_os_timer_t g_self_timer;
static atomic_int g_self_left;
static lkpi_os_sem_t g_entered;
static lkpi_os_sem_t g_release;

static void count_cb(void *arg)
{
    (void)arg;
    (void)atomic_fetch_add(&g_fired, 1);
    (void)lkpi_os_sem_release(g_done);
}

static void noop_cb(void *arg)
{
    (void)arg;
}

static void self_rearm_cb(void *arg)
{
    int left;

    (void)arg;
    (void)atomic_fetch_add(&g_fired, 1);
    left = atomic_fetch_sub(&g_self_left, 1) - 1;
    if (left > 0)
        (void)lkpi_os_timer_start(g_self_timer, 1u);
    else
        (void)lkpi_os_sem_release(g_done);
}

static void slow_cb(void *arg)
{
    (void)arg;
    atomic_store(&g_fired, 1);
    (void)lkpi_os_sem_release(g_entered);
    (void)lkpi_os_sem_acquire(g_release, 5000u);
    atomic_store(&g_fired, 2);
}

static void *release_cb_thread(void *arg)
{
    (void)arg;
    (void)lkpi_os_delay(150u);
    (void)lkpi_os_sem_release(g_release);
    return NULL;
}

static int test_oneshot_fires_once(void)
{
    lkpi_os_timer_t timer;
    int failed = 0;
    int before;

    atomic_store(&g_fired, 0);
    g_done = lkpi_os_sem_new(1u, 0u, NULL);
    if (g_done == NULL)
        return 1;
    timer = lkpi_os_timer_new(count_cb, LKPI_OS_TIMER_ONCE, NULL, NULL);
    if (timer == NULL) {
        lkpi_os_sem_delete(g_done);
        return 1;
    }

    if (lkpi_os_timer_start(timer, 20u) != LKPI_OS_OK || !wait_sem(g_done, 1000u))
        failed = 1;
    before = atomic_load(&g_fired);
    (void)lkpi_os_delay(80u);
    if (atomic_load(&g_fired) != before || before != 1)
        failed = 1;

    (void)lkpi_os_timer_delete(timer);
    (void)lkpi_os_sem_delete(g_done);
    return failed;
}

static int test_self_rearm(void)
{
    lkpi_os_timer_t timer;
    int failed = 0;
    int before;

    atomic_store(&g_fired, 0);
    atomic_store(&g_self_left, 200);
    g_done = lkpi_os_sem_new(1u, 0u, NULL);
    if (g_done == NULL)
        return 1;
    timer = lkpi_os_timer_new(self_rearm_cb, LKPI_OS_TIMER_ONCE, NULL, NULL);
    if (timer == NULL) {
        lkpi_os_sem_delete(g_done);
        return 1;
    }
    g_self_timer = timer;
    if (lkpi_os_timer_start(timer, 1u) != LKPI_OS_OK || !wait_sem(g_done, 3000u))
        failed = 1;
    if (atomic_load(&g_fired) != 200)
        failed = 1;

    before = atomic_load(&g_fired);
    (void)lkpi_os_delay(80u);
    if (atomic_load(&g_fired) != before)
        failed = 1;

    (void)lkpi_os_timer_delete(timer);
    (void)lkpi_os_sem_delete(g_done);
    return failed;
}

static int test_stop_and_restart(void)
{
    lkpi_os_timer_t timer;
    int failed = 0;

    atomic_store(&g_fired, 0);
    g_done = lkpi_os_sem_new(1u, 0u, NULL);
    if (g_done == NULL)
        return 1;
    timer = lkpi_os_timer_new(count_cb, LKPI_OS_TIMER_ONCE, NULL, NULL);
    if (timer == NULL) {
        lkpi_os_sem_delete(g_done);
        return 1;
    }

    (void)lkpi_os_timer_start(timer, 500u);
    (void)lkpi_os_timer_stop(timer);
    (void)lkpi_os_delay(80u);
    if (atomic_load(&g_fired) != 0)
        failed = 1;
    if (lkpi_os_timer_start(timer, 10u) != LKPI_OS_OK || !wait_sem(g_done, 1000u))
        failed = 1;
    if (atomic_load(&g_fired) != 1)
        failed = 1;

    (void)lkpi_os_timer_delete(timer);
    (void)lkpi_os_sem_delete(g_done);
    return failed;
}

static int test_delete_waits_for_callback(void)
{
    lkpi_os_timer_t timer;
    pthread_t release_thread;
    uint64_t start;
    uint64_t elapsed;
    int failed = 0;

    atomic_store(&g_fired, 0);
    g_entered = lkpi_os_sem_new(1u, 0u, NULL);
    g_release = lkpi_os_sem_new(1u, 0u, NULL);
    if (g_entered == NULL || g_release == NULL) {
        if (g_entered != NULL)
            lkpi_os_sem_delete(g_entered);
        if (g_release != NULL)
            lkpi_os_sem_delete(g_release);
        return 1;
    }
    timer = lkpi_os_timer_new(slow_cb, LKPI_OS_TIMER_ONCE, NULL, NULL);
    if (timer == NULL) {
        lkpi_os_sem_delete(g_entered);
        lkpi_os_sem_delete(g_release);
        return 1;
    }
    (void)lkpi_os_timer_start(timer, 10u);

    if (!wait_sem(g_entered, 1000u)) {
        failed = 1;
        /*
         * The timer may still expire while the test unwinds.  Unblock its
         * callback before deleting the timer so an unlucky failure cannot
         * turn into a test hang.
         */
        (void)lkpi_os_sem_release(g_release);
        (void)lkpi_os_timer_delete(timer);
    } else {
        start = now_ms();
        if (pthread_create(&release_thread, NULL, release_cb_thread, NULL) != 0) {
            (void)lkpi_os_sem_release(g_release);
            failed = 1;
        }
        (void)lkpi_os_timer_delete(timer);
        elapsed = now_ms() - start;
        if (!failed)
            (void)pthread_join(release_thread, NULL);
        /*
         * slow_cb does not return until the release thread has waited
         * 150 ms.  timer_delete() must not return while that callback runs,
         * so the observed wait is near that interval, not zero.
         */
        if (atomic_load(&g_fired) != 2 || elapsed < 100u)
            failed = 1;
    }
    lkpi_os_sem_delete(g_entered);
    lkpi_os_sem_delete(g_release);
    return failed;
}

static int test_churn(void)
{
    unsigned int i;

    for (i = 0; i < 2000u; i++) {
        lkpi_os_timer_t timer;

        timer = lkpi_os_timer_new(noop_cb, LKPI_OS_TIMER_ONCE, NULL, NULL);
        if (timer == NULL)
            return 1;
        if (lkpi_os_timer_start(timer, 100000u) != LKPI_OS_OK)
            return 1;
        if (lkpi_os_timer_delete(timer) != LKPI_OS_OK)
            return 1;
    }
    return 0;
}

int main(void)
{
    int failed = 0;

    if (lkpi_os_init() != LKPI_OS_OK) {
        fprintf(stderr, "lkpi-timer: lkpi_os_init failed\n");
        return 1;
    }

    failed |= test_oneshot_fires_once();
    failed |= test_self_rearm();
    failed |= test_stop_and_restart();
    failed |= test_delete_waits_for_callback();
    failed |= test_churn();

    if (failed)
        fprintf(stderr, "lkpi-timer: FAIL\n");
    else
        printf("lkpi-timer: PASS\n");
    return failed ? 1 : 0;
}
