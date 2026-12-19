/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * The two lwIP faces the NXP entry uses: its event-queue mailbox and the one
 * wireless netif record its iface lookup walks.  The rest of the hostap world
 * does not link lwIP; a TAP bridge is the network path on this target.
 */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "lwip/sys.h"
#include "lwip/netif.h"
#include "lwip/netifapi.h"
#include "linux80211/hostap_drv.h"
#include "wm_net.h"

/* ------------------------------------------------------------------ */
/* lwIP mailboxes: the event queue in supp_main.c                      */
/* ------------------------------------------------------------------ */

struct host_mbox {
	pthread_mutex_t	lock;
	pthread_cond_t	cond;
	void		**ring;
	unsigned int	cap;
	unsigned int	head;
	unsigned int	tail;
	unsigned int	used;
};

err_t
sys_mbox_new(sys_mbox_t *mbox, int size)
{
	struct host_mbox *q;

	if (mbox == NULL || size <= 0)
		return ERR_ARG;
	q = calloc(1, sizeof(*q));
	if (q == NULL)
		return ERR_MEM;
	q->cap = (unsigned int)size;
	q->ring = calloc(q->cap, sizeof(q->ring[0]));
	if (q->ring == NULL) {
		free(q);
		return ERR_MEM;
	}
	if (pthread_mutex_init(&q->lock, NULL) != 0 ||
	    pthread_cond_init(&q->cond, NULL) != 0) {
		free(q->ring);
		free(q);
		return ERR_MEM;
	}
	*mbox = q;
	return ERR_OK;
}

int
sys_mbox_valid(sys_mbox_t *mbox)
{
	return mbox != NULL && *mbox != NULL;
}

void
sys_mbox_set_invalid(sys_mbox_t *mbox)
{
	if (mbox != NULL)
		*mbox = NULL;
}

void
sys_mbox_free(sys_mbox_t *mbox)
{
	struct host_mbox *q;

	if (mbox == NULL || *mbox == NULL)
		return;
	q = *mbox;
	pthread_cond_destroy(&q->cond);
	pthread_mutex_destroy(&q->lock);
	free(q->ring);
	free(q);
	*mbox = NULL;
}

static err_t
mbox_push_locked(struct host_mbox *q, void *msg, int block)
{
	int rc = 0;

	while (q->used == q->cap) {
		if (!block)
			return ERR_MEM;
		pthread_cond_wait(&q->cond, &q->lock);
	}
	q->ring[q->tail] = msg;
	q->tail = (q->tail + 1u) % q->cap;
	q->used++;
	pthread_cond_signal(&q->cond);
	return (err_t)rc;
}

err_t
sys_mbox_trypost(sys_mbox_t *mbox, void *msg)
{
	struct host_mbox *q;
	err_t rc;

	if (mbox == NULL || *mbox == NULL)
		return ERR_ARG;
	q = *mbox;
	pthread_mutex_lock(&q->lock);
	rc = mbox_push_locked(q, msg, 0);
	pthread_mutex_unlock(&q->lock);
	return rc;
}

void
sys_mbox_post(sys_mbox_t *mbox, void *msg)
{
	struct host_mbox *q;

	if (mbox == NULL || *mbox == NULL)
		return;
	q = *mbox;
	pthread_mutex_lock(&q->lock);
	(void)mbox_push_locked(q, msg, 1);
	pthread_mutex_unlock(&q->lock);
}

u32_t
sys_arch_mbox_tryfetch(sys_mbox_t *mbox, void **msg)
{
	struct host_mbox *q;
	void *v;

	if (mbox == NULL || *mbox == NULL)
		return SYS_MBOX_EMPTY;
	q = *mbox;
	pthread_mutex_lock(&q->lock);
	if (q->used == 0u) {
		pthread_mutex_unlock(&q->lock);
		return SYS_MBOX_EMPTY;
	}
	v = q->ring[q->head];
	q->head = (q->head + 1u) % q->cap;
	q->used--;
	pthread_cond_signal(&q->cond);
	pthread_mutex_unlock(&q->lock);
	if (msg != NULL)
		*msg = v;
	return 0u;
}

/* ------------------------------------------------------------------ */
/* the one wireless netif record                                       */
/* ------------------------------------------------------------------ */

static struct netif g_sta_netif;
static int g_sta_netif_ready;

static void
host_netif_init(void)
{
	const unsigned char *mac;

	if (g_sta_netif_ready)
		return;
	memset(&g_sta_netif, 0, sizeof(g_sta_netif));
	(void)snprintf(g_sta_netif.name, sizeof(g_sta_netif.name), "wlan0");
	g_sta_netif.hwaddr_len = 6u;
	g_sta_netif.num = 0u;
	if (lkpi_hostap_drv_open(g_sta_netif.name) == 0) {
		mac = lkpi_hostap_drv_mac();
		if (mac != NULL)
			memcpy(g_sta_netif.hwaddr, mac, 6u);
	}
	g_sta_netif_ready = 1;
}

struct netif *
net_get_sta_interface(void)
{
	host_netif_init();
	return &g_sta_netif;
}

struct netif *
net_get_uap_interface(void)
{
	return NULL;
}

struct netif *
net_get_wfd_interface(void)
{
	return NULL;
}

int
netif_get_index(const struct netif *netif)
{
	if (netif == NULL)
		return -1;
	return (int)netif->num + 1;
}

err_t
netifapi_netif_index_to_name(uint8_t index, char *name)
{
	if (name == NULL)
		return ERR_ARG;
	if (index != 1u)
		return ERR_ARG;
	(void)snprintf(name, NETIF_NAMESIZE, "wlan0");
	return ERR_OK;
}
