/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    linux/skbuff.h
 * @brief   Restore skb_share_check()'s failure contract for the GPL world.
 *
 * The BSD KPI face's skb_share_check() (linuxkpi/include/linux/
 * skbuff.h) returns NULL when the private copy fails and leaves the caller's
 * buffer allocated.  Linux frees it, and mac80211's callers are written to
 * that contract:
 *
 *     skb = skb_share_check(skb, GFP_ATOMIC);
 *     if (!skb)
 *             return;          / * the buffer is gone * /
 *
 * so on this port every failed copy leaks the original transmit frame.  The
 * face's skb_cloned() is deliberately conservative (it always answers
 * "shared"), which means every egress frame takes the copy branch and only
 * needs the copy to fail once under pool pressure.  An earlier measurement on
 * 2026-12-10 found the consequence: 68 transmit frames allocated by the egress seam
 * (lkpi_netdev_xmit) were live, on no queue, never released, and the pool
 * they filled then refused the receive path's 32 KB buffers and every later
 * transmit frame - the data plane stopped at the phase transition.
 *
 * This overlay includes the face's header unchanged and replaces that one
 * entry point with the interface's contract.  It lives in the GPL build's
 * first-party shim directory (first on the GPL include path, ahead of the
 * face), and no KPI or BSD-face translation unit sees it.
 */
#ifndef WIFI_GPL_SHIM_LINUX_SKBUFF_H
#define WIFI_GPL_SHIM_LINUX_SKBUFF_H

#include_next <linux/skbuff.h>

static inline __attribute__((__always_inline__)) struct sk_buff *wifi_skb_share_check(struct sk_buff *skb, gfp_t pri)
{
    struct sk_buff *n;

    if (!skb_cloned(skb))
        return skb;
    n = skb_copy(skb, pri);
    if (n == NULL) {
        /* the interface's failure contract: the caller's buffer is
		 * gone, not left for a later owner */
        kfree_skb(skb);
        return NULL;
    }
    kfree_skb(skb);
    return n;
}

#define skb_share_check(skb, pri) wifi_skb_share_check((skb), (pri))

#endif /* WIFI_GPL_SHIM_LINUX_SKBUFF_H */
