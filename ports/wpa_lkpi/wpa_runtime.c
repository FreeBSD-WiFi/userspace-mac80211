/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * wpa_supplicant task and event queue for the in-process station port.
 *
 * The event loop and OS primitives are the host's first-party lkpi_os POSIX
 * abstraction; the supplicant core, its configuration and its driver API are
 * upstream 2.12.  The task itself is a joinable pthread owned by this file.
 * Nothing here is hostapd: the AP role uses hostapd 2.12 via ports/hostap.
 */
#include "includes.h"

#include <pthread.h>

#include "utils/common.h"
#include "utils/eloop.h"
#include "wpa_supplicant/config.h"
#include "wpa_supplicant/wpa_supplicant_i.h"

#include "lkpi_os.h"
#include "wpa_lkpi_runtime.h"

#define LKPI_WPA_QUEUE_MAX	32

lkpi_os_event_t lkpi_wpa_event_handle;
lkpi_os_mutex_t lkpi_wpa_supplicant_mutex;

static lkpi_os_mutex_t s_queue_mutex;
static lkpi_os_sem_t s_ready;
static lkpi_os_sem_t s_done;
static pthread_t s_wpa_thread;
static int s_wpa_thread_valid;

static struct wpa_supplicant *s_iface;
static char s_ifname[17];

static struct lkpi_wpa_msg *s_queue_head;
static struct lkpi_wpa_msg *s_queue_tail;
static unsigned int s_queue_count;
static int s_started;
static int s_handles_ready;
static int s_start_error;

struct lkpi_wpa_msg {
	struct lkpi_wpa_msg *next;
	void *ctx;
	enum wpa_event_type event;
	int has_data;
	union wpa_event_data data;
	u8 eapol_src[ETH_ALEN];
	u8 eapol_data[];
};

static void *lkpi_wpa_main_task(void *arg);

static void
lkpi_wpa_join_thread(void)
{
	if (s_wpa_thread_valid) {
		(void)pthread_join(s_wpa_thread, NULL);
		s_wpa_thread_valid = 0;
	}
}

static void
lkpi_wpa_queue_drain(void)
{
	struct lkpi_wpa_msg *msg;

	if (!s_handles_ready)
		return;
	(void)lkpi_os_mutex_acquire(s_queue_mutex, LKPI_OS_WAIT_FOREVER);
	msg = s_queue_head;
	s_queue_head = NULL;
	s_queue_tail = NULL;
	s_queue_count = 0;
	(void)lkpi_os_mutex_release(s_queue_mutex);
	while (msg != NULL) {
		struct lkpi_wpa_msg *next = msg->next;

		os_free(msg);
		msg = next;
	}
}

static int
lkpi_wpa_queue_push(struct lkpi_wpa_msg *msg)
{
	if (!s_handles_ready) {
		os_free(msg);
		return -1;
	}
	(void)lkpi_os_mutex_acquire(s_queue_mutex, LKPI_OS_WAIT_FOREVER);
	if (s_queue_count >= LKPI_WPA_QUEUE_MAX) {
		(void)lkpi_os_mutex_release(s_queue_mutex);
		os_free(msg);
		return -1;
	}
	msg->next = NULL;
	if (s_queue_tail != NULL)
		s_queue_tail->next = msg;
	else
		s_queue_head = msg;
	s_queue_tail = msg;
	s_queue_count++;
	(void)lkpi_os_mutex_release(s_queue_mutex);

	(void)lkpi_os_event_set(lkpi_wpa_event_handle,
	    1U << LKPI_WPA_EVENT_QUEUE);
	return 0;
}

int
lkpi_wpa_post_event(void *ctx, enum wpa_event_type event)
{
	struct lkpi_wpa_msg *msg;

	if (ctx == NULL || !s_started)
		return -1;
	msg = os_zalloc(sizeof(*msg));
	if (msg == NULL)
		return -1;
	msg->ctx = ctx;
	msg->event = event;
	return lkpi_wpa_queue_push(msg);
}

int
lkpi_wpa_post_eapol(void *ctx, const u8 *src, const u8 *data, size_t len)
{
	struct lkpi_wpa_msg *msg;

	if (ctx == NULL || src == NULL || data == NULL || len == 0u ||
	    !s_started)
		return -1;
	msg = os_zalloc(sizeof(*msg) + len);
	if (msg == NULL)
		return -1;
	msg->ctx = ctx;
	msg->event = EVENT_EAPOL_RX;
	msg->has_data = 1;
	os_memcpy(msg->eapol_src, src, ETH_ALEN);
	os_memcpy(msg->eapol_data, data, len);
	msg->data.eapol_rx.src = msg->eapol_src;
	msg->data.eapol_rx.data = msg->eapol_data;
	msg->data.eapol_rx.data_len = len;
	msg->data.eapol_rx.encrypted = FRAME_ENCRYPTION_UNKNOWN;
	msg->data.eapol_rx.link_id = -1;
	return lkpi_wpa_queue_push(msg);
}

void
process_wpa_supplicant_event(void)
{
	struct lkpi_wpa_msg *msg;

	if (!s_handles_ready)
		return;
	(void)lkpi_os_mutex_acquire(s_queue_mutex, LKPI_OS_WAIT_FOREVER);
	msg = s_queue_head;
	s_queue_head = NULL;
	s_queue_tail = NULL;
	s_queue_count = 0;
	(void)lkpi_os_mutex_release(s_queue_mutex);

	while (msg != NULL) {
		struct lkpi_wpa_msg *next = msg->next;

		wpa_supplicant_event(msg->ctx, msg->event,
				     msg->has_data ? &msg->data : NULL);
		os_free(msg);
		msg = next;
	}
}

static void *
lkpi_wpa_main_task(void *arg)
{
	struct wpa_params params;
	struct wpa_interface *ifaces = NULL;
	struct wpa_global *global = NULL;
	struct wpa_supplicant *wpa_s = NULL;
	int exitcode = -1;

	(void)arg;
	os_memset(&params, 0, sizeof(params));
	params.wpa_debug_level = CONFIG_LKPI_WPA_DEBUG_LEVEL;

	if (os_program_init() != 0)
		goto fail;
	global = wpa_supplicant_init(&params);
	if (global == NULL) {
		wpa_printf(MSG_ERROR, "lkpi: wpa_supplicant_init failed");
		goto fail;
	}
	ifaces = os_zalloc(sizeof(*ifaces));
	if (ifaces == NULL)
		goto fail;
	ifaces[0].ifname = s_ifname;
	ifaces[0].driver = "lkpi";
	ifaces[0].confname = NULL;
	ifaces[0].ctrl_interface = NULL;
	wpa_s = wpa_supplicant_add_iface(global, &ifaces[0], NULL);
	if (wpa_s == NULL) {
		wpa_printf(MSG_ERROR, "lkpi: wpa_supplicant_add_iface(%s) failed",
			   s_ifname);
		goto fail;
	}
	if (lkpi_wpa_sta_configure(wpa_s) != 0) {
		wpa_printf(MSG_ERROR, "lkpi: sta network configuration failed");
		goto fail;
	}

	s_iface = wpa_s;
	s_start_error = 0;
	(void)lkpi_os_sem_release(s_ready);

	exitcode = wpa_supplicant_run(global);
	if (exitcode != 0)
		wpa_printf(MSG_ERROR, "lkpi: wpa_supplicant_run exitcode=%d",
			   exitcode);
	wpa_supplicant_deinit(global);
	global = NULL;
	s_iface = NULL;
	os_free(ifaces);
	ifaces = NULL;
	os_program_deinit();

	(void)lkpi_os_sem_release(s_done);
	return NULL;

fail:
	if (global != NULL)
		wpa_supplicant_deinit(global);
	s_iface = NULL;
	os_free(ifaces);
	os_program_deinit();
	s_start_error = -1;
	(void)lkpi_os_sem_release(s_ready);
	(void)lkpi_os_sem_release(s_done);
	return NULL;
}

static void
lkpi_wpa_release_handles(void)
{
	lkpi_wpa_queue_drain();
	if (s_ready != NULL) {
		(void)lkpi_os_sem_delete(s_ready);
		s_ready = NULL;
	}
	if (s_done != NULL) {
		(void)lkpi_os_sem_delete(s_done);
		s_done = NULL;
	}
	if (s_queue_mutex != NULL) {
		(void)lkpi_os_mutex_delete(s_queue_mutex);
		s_queue_mutex = NULL;
	}
	if (lkpi_wpa_event_handle != NULL) {
		(void)lkpi_os_event_delete(lkpi_wpa_event_handle);
		lkpi_wpa_event_handle = NULL;
	}
	if (lkpi_wpa_supplicant_mutex != NULL) {
		(void)lkpi_os_mutex_delete(lkpi_wpa_supplicant_mutex);
		lkpi_wpa_supplicant_mutex = NULL;
	}
	s_handles_ready = 0;
}

int
lkpi_wpa_start(const char *ifname)
{
	int rc;

	if (s_started)
		return -EBUSY;
	if (ifname == NULL || os_strlen(ifname) >= sizeof(s_ifname))
		return -EINVAL;

	os_strlcpy(s_ifname, ifname, sizeof(s_ifname));
	s_queue_head = NULL;
	s_queue_tail = NULL;
	s_queue_count = 0;
	s_iface = NULL;
	s_start_error = 0;

	lkpi_wpa_supplicant_mutex = lkpi_os_mutex_new(NULL);
	lkpi_wpa_event_handle = lkpi_os_event_new();
	s_queue_mutex = lkpi_os_mutex_new(NULL);
	s_ready = lkpi_os_sem_new(1u, 0u, NULL);
	s_done = lkpi_os_sem_new(1u, 0u, NULL);
	if (lkpi_wpa_supplicant_mutex == NULL ||
	    lkpi_wpa_event_handle == NULL || s_queue_mutex == NULL ||
	    s_ready == NULL || s_done == NULL)
		goto err;
	s_handles_ready = 1;
	s_started = 1;

	rc = pthread_create(&s_wpa_thread, NULL, lkpi_wpa_main_task, NULL);
	if (rc != 0) {
		wpa_printf(MSG_ERROR, "lkpi: wpa task create failed: %d", rc);
		s_started = 0;
		lkpi_wpa_release_handles();
		return -1;
	}
	s_wpa_thread_valid = 1;

	rc = lkpi_os_sem_acquire(s_ready, LKPI_OS_WAIT_FOREVER);
	if (rc != LKPI_OS_OK || s_start_error != 0) {
		if (s_start_error == 0)
			s_start_error = -1;
		/*
		 * The task posts ready before it exits on the failure path and
		 * posts done at the very end; wait for that end and reap the
		 * thread before the handles are released.
		 */
		(void)lkpi_os_sem_acquire(s_done, LKPI_OS_WAIT_FOREVER);
		lkpi_wpa_join_thread();
		s_started = 0;
		lkpi_wpa_release_handles();
		return -1;
	}
	return 0;

err:
	s_started = 0;
	lkpi_wpa_release_handles();
	return -1;
}

void
lkpi_wpa_stop(void)
{
	if (!s_started)
		return;
	s_started = 0;
	eloop_terminate();
	(void)lkpi_os_event_set(lkpi_wpa_event_handle,
	    1U << LKPI_WPA_EVENT_DUMMY);
	(void)lkpi_os_sem_acquire(s_done, LKPI_OS_WAIT_FOREVER);
	lkpi_wpa_join_thread();
	s_iface = NULL;
	/* the task has posted done and has been joined; release its handles */
	lkpi_wpa_release_handles();
}

struct wpa_supplicant *
lkpi_wpa_iface(void)
{
	return s_iface;
}
