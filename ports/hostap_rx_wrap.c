/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    hostap_rx_wrap.c
 * @brief   The link seam that feeds hostapd's AP MLME: the management frames
 *          mac80211 hands to userspace, queued out of the RX path.
 *
 * On Linux an AP's probe request / auth / assoc request reach hostapd through
 * cfg80211_rx_mgmt_ext() (stack/mac80211/rx.c:3999).  This image has no netlink
 * socket (ADR 2026-10-11-nl80211-scope, D1), so the port takes that call over
 * with a link-time --wrap - the same shape as tx_dequeue_context.c - and hands
 * the frame to the imported hostapd stack instead of to a netlink socket.
 *
 * Context split (the same one the previous hand-written MLME used, and for the
 * same reason): this runs inside mac80211's RX handler with rx_path_lock held,
 * so it only memcpy()s under a critical section.  The frame is delivered to
 * hostapd later, from a task (lkpi_hostap_poll), because hostapd's event post
 * yields the CPU and because the MLME's nl80211 commands must not run in the RX
 * path.  The wrap returns false, so mac80211 still treats the frame as
 * unhandled and frees the skb on its own.
 *
 * Everything that is not an AP management frame goes to the real function, so
 * the station-side rounds (C4/C5/C6) are bit-for-bit unaffected.
 */
#include "linuxkpi_core.h"

#include <linux/ieee80211.h>
#include <net/cfg80211.h>

#include "linux80211/hostap_ap.h"

#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
#include "hostap/include/hostap_rx_census.h"

static unsigned int
hostap_rx_mgmt_subtype(const void *frame, unsigned int len)
{
	const unsigned char *p = frame;

	if (p == NULL || len < 2u || ((p[0] >> 2) & 0x3u) != 0u)
		return HOSTAP_RX_CENSUS_SUBTYPES;
	return (unsigned int)((p[0] >> 4) & 0xfu);
}
#endif

#define HOSTAP_RX_MAX		512u
#define HOSTAP_RX_QUEUE		16u

/* FullMAC AP station notifications (see hostap_ap.h).  The vendor calls
 * cfg80211_new_sta / cfg80211_del_sta_sinfo from the RX/assoc path; this path
 * only copies the MAC and (bounded) assoc request IEs under the lock. */
#define HOSTAP_STA_QUEUE	8u
#define HOSTAP_STA_IES_MAX	1024u

enum hostap_sta_kind {
	HOSTAP_STA_ASSOC = 0,
	HOSTAP_STA_DEL,
};

struct hostap_sta_record {
	unsigned int	kind;
	unsigned int	ies_len;
	unsigned char	mac[6];
	unsigned char	ies[HOSTAP_STA_IES_MAX];
};

struct hostap_rx_frame {
	unsigned int	len;
	int		freq;
	unsigned char	buf[HOSTAP_RX_MAX];
};

static struct hostap_rx_frame hostap_rx_queue[HOSTAP_RX_QUEUE];
static unsigned int hostap_rx_head;
static unsigned int hostap_rx_tail;
static unsigned int hostap_rx_dropped;

static struct hostap_sta_record hostap_sta_queue[HOSTAP_STA_QUEUE];
static unsigned int hostap_sta_head;
static unsigned int hostap_sta_tail;
static unsigned int hostap_sta_queued;
static unsigned int hostap_sta_delivered;
static unsigned int hostap_sta_dropped;

static DEFINE_SPINLOCK(hostap_rx_lock);

bool __real_cfg80211_rx_mgmt_ext(struct wireless_dev *wdev,
				 struct cfg80211_rx_info *info);

int
lkpi_hostap_rx_push(const void *frame, unsigned int len, int freq)
{
	struct hostap_rx_frame *slot;
	unsigned long flags;
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
	unsigned int subtype;
	unsigned int depth;
#endif

	if (frame == NULL || len < 24u || len > HOSTAP_RX_MAX)
		return -EINVAL;
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
	subtype = hostap_rx_mgmt_subtype(frame, len);
#endif
	spin_lock_irqsave(&hostap_rx_lock, flags);
	if (hostap_rx_head - hostap_rx_tail >= HOSTAP_RX_QUEUE) {
		hostap_rx_dropped++;
		spin_unlock_irqrestore(&hostap_rx_lock, flags);
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
		hostap_rx_census_note_dropped(subtype);
#endif
		return 0;
	}
	slot = &hostap_rx_queue[hostap_rx_head % HOSTAP_RX_QUEUE];
	slot->len = len;
	slot->freq = freq;
	memcpy(slot->buf, frame, len);
	hostap_rx_head++;
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
	depth = hostap_rx_head - hostap_rx_tail;
#endif
	spin_unlock_irqrestore(&hostap_rx_lock, flags);
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
	hostap_rx_census_note_queued(subtype);
	hostap_rx_census_note_queue_depth(depth);
#endif
	return 1;
}

static int
hostap_sta_push(unsigned int kind, const unsigned char mac[6],
		const void *ies, unsigned int ies_len)
{
	struct hostap_sta_record *slot;
	unsigned long flags;

	if (mac == NULL)
		return -EINVAL;
	if (ies_len > HOSTAP_STA_IES_MAX)
		ies_len = 0;
	spin_lock_irqsave(&hostap_rx_lock, flags);
	if (hostap_sta_head - hostap_sta_tail >= HOSTAP_STA_QUEUE) {
		hostap_sta_dropped++;
		spin_unlock_irqrestore(&hostap_rx_lock, flags);
		return -ENOSPC;
	}
	slot = &hostap_sta_queue[hostap_sta_head % HOSTAP_STA_QUEUE];
	slot->kind = kind;
	slot->ies_len = ies_len;
	memcpy(slot->mac, mac, 6);
	if (ies_len != 0u && ies != NULL)
		memcpy(slot->ies, ies, ies_len);
	hostap_sta_head++;
	hostap_sta_queued++;
	spin_unlock_irqrestore(&hostap_rx_lock, flags);
	return 0;
}

int
lkpi_hostap_poll(void)
{
	struct hostap_rx_frame frame;
	struct hostap_sta_record sta;
	unsigned long flags;
	int rc;

	for (;;) {
		spin_lock_irqsave(&hostap_rx_lock, flags);
		if (hostap_rx_head == hostap_rx_tail) {
			spin_unlock_irqrestore(&hostap_rx_lock, flags);
			break;
		}
		frame = hostap_rx_queue[hostap_rx_tail % HOSTAP_RX_QUEUE];
		hostap_rx_tail++;
		spin_unlock_irqrestore(&hostap_rx_lock, flags);

#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
		hostap_rx_census_note_delivered(
		    hostap_rx_mgmt_subtype(frame.buf, frame.len));
#endif
		rc = lkpi_hostap_mgmt_rx(frame.buf, frame.len, frame.freq);
		if (rc != 0)
			return rc;
	}
	for (;;) {
		spin_lock_irqsave(&hostap_rx_lock, flags);
		if (hostap_sta_head == hostap_sta_tail) {
			spin_unlock_irqrestore(&hostap_rx_lock, flags);
			return 0;
		}
		sta = hostap_sta_queue[hostap_sta_tail % HOSTAP_STA_QUEUE];
		hostap_sta_tail++;
		spin_unlock_irqrestore(&hostap_rx_lock, flags);
		if (sta.kind == HOSTAP_STA_DEL)
			rc = lkpi_hostap_sta_del(sta.mac);
		else
			rc = lkpi_hostap_sta_assoc(sta.mac, sta.ies, sta.ies_len);
		if (rc != 0)
			return rc;
		hostap_sta_delivered++;
	}
}

void
lkpi_hostap_sta_queue_counts(unsigned *queued, unsigned *dropped,
			     unsigned *delivered)
{
	if (queued != NULL)
		*queued = hostap_sta_queued;
	if (dropped != NULL)
		*dropped = hostap_sta_dropped;
	if (delivered != NULL)
		*delivered = hostap_sta_delivered;
}

bool
__wrap_cfg80211_rx_mgmt_ext(struct wireless_dev *wdev,
			    struct cfg80211_rx_info *info)
{
	const struct ieee80211_hdr *hdr;

	if (wdev == NULL || info == NULL || info->buf == NULL ||
	    wdev->iftype != NL80211_IFTYPE_AP || info->len < 24u)
		goto real;

	hdr = (const struct ieee80211_hdr *)info->buf;
	if (!ieee80211_is_mgmt(hdr->frame_control))
		goto real;

	/* every management subtype hostapd's MLME may own: probe/auth/assoc/
	 * reassoc requests, deauth, disassoc and the action frames the kernel
	 * did not consume (public action, SA query, ...) */
#if defined(CONFIG_DIAG_HOSTAP_RX_CENSUS)
	hostap_rx_census_note_cfg(
	    hostap_rx_mgmt_subtype(info->buf, (unsigned int)info->len));
#endif
	(void)lkpi_hostap_rx_push((const unsigned char *)info->buf,
				  (unsigned int)info->len, info->freq);
	return false;

real:
	return __real_cfg80211_rx_mgmt_ext(wdev, info);
}

/*
 * FullMAC AP station notifications.  The vendor driver calls cfg80211_new_sta
 * (with the assoc request IEs in sinfo) and cfg80211_del_sta_sinfo; there is
 * no nl80211 listener in this image, so the real function's multicast would
 * only allocate and drop a message.  The AP interface forwards a copy to
 * hostapd through the task-context poll above instead.
 */
void __real_cfg80211_new_sta(struct wireless_dev *wdev,
			     const unsigned char *mac_addr,
			     struct station_info *sinfo, gfp_t gfp);
void __real_cfg80211_del_sta_sinfo(struct wireless_dev *wdev,
				   const unsigned char *mac_addr,
				   struct station_info *sinfo, gfp_t gfp);

void
__wrap_cfg80211_new_sta(struct wireless_dev *wdev,
			const unsigned char *mac_addr,
			struct station_info *sinfo, gfp_t gfp)
{
	const unsigned char *ies = NULL;
	unsigned int ies_len = 0u;

	if (wdev == NULL || mac_addr == NULL ||
	    wdev->iftype != NL80211_IFTYPE_AP) {
		__real_cfg80211_new_sta(wdev, mac_addr, sinfo, gfp);
		return;
	}
	if (sinfo != NULL && sinfo->assoc_req_ies != NULL &&
	    sinfo->assoc_req_ies_len != 0u) {
		ies = sinfo->assoc_req_ies;
		ies_len = (unsigned int)sinfo->assoc_req_ies_len;
	}
	(void)hostap_sta_push(HOSTAP_STA_ASSOC, mac_addr, ies, ies_len);
}

void
__wrap_cfg80211_del_sta_sinfo(struct wireless_dev *wdev,
			      const unsigned char *mac_addr,
			      struct station_info *sinfo, gfp_t gfp)
{
	if (wdev == NULL || mac_addr == NULL ||
	    wdev->iftype != NL80211_IFTYPE_AP) {
		__real_cfg80211_del_sta_sinfo(wdev, mac_addr, sinfo, gfp);
		return;
	}
	(void)hostap_sta_push(HOSTAP_STA_DEL, mac_addr, NULL, 0u);
}
