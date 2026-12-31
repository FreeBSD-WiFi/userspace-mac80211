/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host-side mac80211 TXQ / BA / station snapshot for the intermittent
 * TX/control stall investigation.  This file is compiled in the GPL world so
 * it can read the private mac80211 station and txq views; the host entry
 * driver module's host ops call into it on SIGUSR1.
 */

#include <linux/etherdevice.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/rcupdate.h>
#include <linux/types.h>

#include <net/cfg80211.h>
#include <net/mac80211.h>

#include "ieee80211_i.h"
#include "main.h"
#include "hci.h"
#include "phy.h"
#include "reg.h"
#include "regd.h"
#include "sta_info.h"

#include <stdio.h>
#include <string.h>

#include "rtw88_host.h"

static const char *const qstop_names[] = {
    "driver",     "ps",    "csa",           "aggregation", "suspend",       "skb_add",
    "offchannel", "flush", "tdls_teardown", "reserve_tid", "iftype_change",
};

static void host_diag_decode_rx_rate(u32 rate, char *buf, size_t len)
{
    unsigned int type = STA_STATS_GET(TYPE, rate);
    unsigned int bw = STA_STATS_GET(BW, rate);
    unsigned int mcs = 0u, nss = 0u, sgi = 0u;
    const char *tname = "?";
    const char *bwname = "?";

    switch (type) {
        case STA_STATS_RATE_TYPE_HT:
            tname = "HT";
            mcs = STA_STATS_GET(HT_MCS, rate);
            sgi = STA_STATS_GET(SGI, rate);
            break;
        case STA_STATS_RATE_TYPE_VHT:
            tname = "VHT";
            mcs = STA_STATS_GET(VHT_MCS, rate);
            nss = STA_STATS_GET(VHT_NSS, rate);
            sgi = STA_STATS_GET(SGI, rate);
            break;
        case STA_STATS_RATE_TYPE_HE:
            tname = "HE";
            mcs = STA_STATS_GET(HE_MCS, rate);
            nss = STA_STATS_GET(HE_NSS, rate);
            break;
        case STA_STATS_RATE_TYPE_LEGACY:
            tname = "legacy";
            mcs = STA_STATS_GET(LEGACY_IDX, rate);
            break;
        default:
            break;
    }
    switch (bw) {
        case 0:
            bwname = "20";
            break;
        case 1:
            bwname = "5";
            break;
        case 2:
            bwname = "10";
            break;
        case 3:
            bwname = "40";
            break;
        case 4:
            bwname = "80";
            break;
        case 5:
            bwname = "160";
            break;
    }
    (void)snprintf(buf, len, "%s bw=%s mcs=%u nss=%u sgi=%u", tname, bwname, mcs, nss, sgi);
}

static void host_diag_txq(const char *tag, unsigned int tid, struct ieee80211_txq *txq)
{
    struct txq_info *txqi;
    unsigned long frames = 0u, bytes = 0u;

    if (txq == NULL)
        return;
    txqi = to_txq_info(txq);
    ieee80211_txq_get_depth(txq, &frames, &bytes);
    fprintf(stderr,
            "host: TXDIAG txq %s tid=%u ac=%u depth=%lu/%lu backlog=%u/%u "
            "frags=%u flags=0x%lx stop=%d ampdu=%d no_amsdu=%d dirty=%d "
            "scheduled=%d\n",
            tag, tid, (unsigned int)txq->ac, frames, bytes, txqi->tin.backlog_packets, txqi->tin.backlog_bytes,
            txqi->frags.qlen, txqi->flags, test_bit(IEEE80211_TXQ_STOP, &txqi->flags),
            test_bit(IEEE80211_TXQ_AMPDU, &txqi->flags), test_bit(IEEE80211_TXQ_NO_AMSDU, &txqi->flags),
            test_bit(IEEE80211_TXQ_DIRTY, &txqi->flags), !list_empty(&txqi->schedule_order));
}

static void host_diag_rate(const char *tag, const struct rate_info *ri)
{
    if ((ri->flags & RATE_INFO_FLAGS_MCS) != 0u) {
        fprintf(stderr, " %s=HT mcs=%u bw=%u flags=0x%x", tag, ri->mcs, ri->bw, ri->flags);
    } else if ((ri->flags & RATE_INFO_FLAGS_VHT_MCS) != 0u) {
        fprintf(stderr, " %s=VHT mcs=%u nss=%u bw=%u flags=0x%x", tag, ri->mcs, ri->nss, ri->bw, ri->flags);
    } else if ((ri->flags & RATE_INFO_FLAGS_HE_MCS) != 0u) {
        fprintf(stderr, " %s=HE mcs=%u nss=%u bw=%u flags=0x%x", tag, ri->mcs, ri->nss, ri->bw, ri->flags);
    } else {
        fprintf(stderr, " %s=legacy=%u bw=%u flags=0x%x", tag, ri->legacy, ri->bw, ri->flags);
    }
}

static const struct host_diag_pwr_rate {
    const char *name;
    u8 rate;
} host_diag_pwr_rates[] = {
    { "6M", DESC_RATE6M },
    { "54M", DESC_RATE54M },
    { "HT0", DESC_RATEMCS0 },
    { "HT7", DESC_RATEMCS7 },
    { "HT15", DESC_RATEMCS15 },
    { "VHT1SS0", DESC_RATEVHT1SS_MCS0 },
    { "VHT2SS9", DESC_RATEVHT2SS_MCS9 },
};

/*
 * rtw88 radio configuration: regulatory/TX-power table and the hardware
 * retry/fallback registers.  rtw88 programs TX power from its own efuse and
 * regulatory tables, while mac80211's retry_short/retry_long live in
 * hw->conf and are only observed by this port's driver ops for some chips.
 * Print both so a configuration mismatch is visible next to a stall.
 */
static void host_diag_rtw_radio(struct rtw_dev *rtwdev)
{
    struct rtw_hal *hal = &rtwdev->hal;
    struct rtw_txq *rtxq;
    struct rtw_power_params pwr[RTW_RF_PATH_MAX][ARRAY_SIZE(host_diag_pwr_rates)];
    u8 pwr_idx[RTW_RF_PATH_MAX][ARRAY_SIZE(host_diag_pwr_rates)];
    unsigned int rtw_txqs = 0u;
    u8 paths, regd, ch, band, bw;
    u16 retry_limit, bar_mode2;
    u32 dar_frc, dar_frch, rar_frch;
    char alpha0 = '?', alpha1 = '?';
    u8 cc0 = 0u, cc1 = 0u;
    u8 txpwr_regd_2g = 0u, txpwr_regd_5g = 0u;
    int regd_state = -1;
    u8 max_power_index = 0u;
    bool old_fb_limit = false;
    unsigned int path, i;

    paths = hal->rf_path_num;
    if (paths > RTW_RF_PATH_MAX)
        paths = RTW_RF_PATH_MAX;

    mutex_lock(&rtwdev->mutex);
    mutex_lock(&hal->tx_power_mutex);
    ch = hal->current_channel;
    band = hal->current_band_type;
    bw = hal->current_band_width;
    regd = rtw_regd_get(rtwdev);
    regd_state = (int)rtwdev->regd.state;
    if (rtwdev->regd.regulatory != NULL) {
        alpha0 = rtwdev->regd.regulatory->alpha2[0];
        alpha1 = rtwdev->regd.regulatory->alpha2[1];
        txpwr_regd_2g = rtwdev->regd.regulatory->txpwr_regd_2g;
        txpwr_regd_5g = rtwdev->regd.regulatory->txpwr_regd_5g;
    }
    cc0 = rtwdev->efuse.country_code[0];
    cc1 = rtwdev->efuse.country_code[1];
    max_power_index = rtwdev->chip->max_power_index;
    old_fb_limit = rtwdev->chip->old_datarate_fb_limit;
    retry_limit = rtw_read16(rtwdev, REG_RETRY_LIMIT);
    dar_frc = rtw_read32(rtwdev, REG_DARFRC);
    dar_frch = rtw_read32(rtwdev, REG_DARFRCH);
    rar_frch = rtw_read32(rtwdev, REG_RARFRCH);
    bar_mode2 = rtw_read16(rtwdev, REG_BAR_MODE_CTRL + 2);
    for (path = 0u; path < paths; path++) {
        for (i = 0u; i < ARRAY_SIZE(host_diag_pwr_rates); i++) {
            u8 rate = host_diag_pwr_rates[i].rate;

            pwr_idx[path][i] = hal->tx_pwr_tbl[path][rate];
            memset(&pwr[path][i], 0, sizeof(pwr[path][i]));
            rtw_get_tx_power_params(rtwdev, path, rate, bw, ch, regd, &pwr[path][i]);
        }
    }
    mutex_unlock(&hal->tx_power_mutex);
    mutex_unlock(&rtwdev->mutex);

    spin_lock_bh(&rtwdev->txq_lock);
    list_for_each_entry(rtxq, &rtwdev->txqs, list) rtw_txqs++;
    spin_unlock_bh(&rtwdev->txq_lock);

    fprintf(stderr,
            "host: TXDIAG rtw radio channel=%u band=%u bw=%u regd=%u "
            "alpha=%c%c cc=%02x%02x state=%d txpwr_regd=%u/%u max_idx=0x%x "
            "old_fb_limit=%d paths=%u\n",
            ch, band, bw, regd, alpha0, alpha1, cc0, cc1, regd_state, txpwr_regd_2g, txpwr_regd_5g, max_power_index,
            old_fb_limit, paths);
    fprintf(stderr,
            "host: TXDIAG rtw hwretry raw=0x%04x srl=%u lrl=%u "
            "dar_frc=0x%08x dar_frch=0x%08x rar_frch=0x%08x "
            "bar_mode2=0x%04x\n",
            retry_limit, (retry_limit >> 8) & 0x3fu, retry_limit & 0x3fu, dar_frc, dar_frch, rar_frch, bar_mode2);
    for (path = 0u; path < paths; path++) {
        fprintf(stderr, "host: TXDIAG rtw pwr path=%c", path == 0u ? 'A' : (path == 1u ? 'B' : '?'));
        for (i = 0u; i < ARRAY_SIZE(host_diag_pwr_rates); i++) {
            fprintf(stderr, " %s:idx=%u(base=%u,off=%d,lmt=%d,sar=%d,rem=%d)", host_diag_pwr_rates[i].name,
                    pwr_idx[path][i], pwr[path][i].pwr_base, pwr[path][i].pwr_offset, pwr[path][i].pwr_limit,
                    pwr[path][i].pwr_sar, pwr[path][i].pwr_remnant);
        }
        fprintf(stderr, "\n");
    }
    fprintf(stderr, "host: TXDIAG rtw tx_work=%d/%d/%d ba_work=%d/%d/%d txqs=%u\n",
            READ_ONCE(rtwdev->tx_work.wk_queued), READ_ONCE(rtwdev->tx_work.wk_running),
            READ_ONCE(rtwdev->tx_work.wk_cancelled), READ_ONCE(rtwdev->ba_work.wk_queued),
            READ_ONCE(rtwdev->ba_work.wk_running), READ_ONCE(rtwdev->ba_work.wk_cancelled), rtw_txqs);
}

void rtw88_host_tx_diag_dump(struct net_device *dev, const unsigned char bssid[6])
{
    struct ieee80211_vif *vif;
    struct ieee80211_sub_if_data *sdata;
    struct ieee80211_local *local;
    struct ieee80211_sta *pubsta;
    struct sta_info *sta;
    struct rtw_sta_info *rsi;
    struct ieee80211_txq *txq;
    struct ieee80211_tx_rate txrate;
    struct rate_info txri;
    struct rtw_dev *rtwdev;
    unsigned long long rxbytes;
    int any_qstop = 0;
    unsigned int tid, q, reason;
    u32 rxrate;
    char rxbuf[96];

    if (dev == NULL || dev->ieee80211_ptr == NULL || bssid == NULL) {
        fprintf(stderr, "host: TXDIAG no device\n");
        return;
    }
    vif = wdev_to_ieee80211_vif(dev->ieee80211_ptr);
    if (vif == NULL) {
        fprintf(stderr, "host: TXDIAG no vif\n");
        return;
    }
    sdata = vif_to_sdata(vif);
    local = sdata->local;
    rtwdev = local->hw.priv;

    fprintf(stderr, "host: TXDIAG vif name=%s chan=%u width=%u center=%u/%u\n", sdata->name,
            vif->bss_conf.chanreq.oper.chan != NULL ? vif->bss_conf.chanreq.oper.chan->center_freq : 0u,
            (unsigned int)vif->bss_conf.chanreq.oper.width, vif->bss_conf.chanreq.oper.center_freq1,
            vif->bss_conf.chanreq.oper.center_freq2);
    fprintf(stderr,
            "host: TXDIAG cfg power_level=%d user_power=%d bss_txpower=%d "
            "retry cfg=%u/%u hw=%u/%u max_data=%u\n",
            local->hw.conf.power_level, local->user_power_level, vif->bss_conf.txpower, local->hw.wiphy->retry_short,
            local->hw.wiphy->retry_long, local->hw.conf.short_frame_max_tx_count,
            local->hw.conf.long_frame_max_tx_count, local->hw.wiphy->max_data_retry_count);

    rcu_read_lock();
    pubsta = ieee80211_find_sta(vif, bssid);
    if (pubsta == NULL) {
        fprintf(stderr, "host: TXDIAG no station\n");
        rcu_read_unlock();
        return;
    }
    sta = container_of(pubsta, struct sta_info, sta);
    rsi = (struct rtw_sta_info *)pubsta->drv_priv;

    fprintf(stderr,
            "host: TXDIAG sta=%02x:%02x:%02x:%02x:%02x:%02x state=%d "
            "uploaded=%d flags=0x%lx mld=%d\n",
            sta->addr[0], sta->addr[1], sta->addr[2], sta->addr[3], sta->addr[4], sta->addr[5], (int)sta->sta_state,
            sta->uploaded, sta->_flags, pubsta->mlo);
    fprintf(stderr,
            "host: TXDIAG link bw=%u rx_nss=%u op_bw=%u op_nss=%u capa_nss=%u "
            "ht=%d vht=%d he=%d\n",
            (unsigned int)pubsta->deflink.bandwidth, (unsigned int)pubsta->deflink.rx_nss,
            (unsigned int)sta->deflink.op_mode_bw, (unsigned int)sta->deflink.op_mode_nss,
            (unsigned int)sta->deflink.capa_nss, pubsta->deflink.ht_cap.ht_supported,
            pubsta->deflink.vht_cap.vht_supported, pubsta->deflink.he_cap.has_he);
    fprintf(stderr,
            "host: TXDIAG ap ht_ampdu_exp=%u ht_ampdu_density=%u "
            "vht_cap=0x%08x vht_ampdu_exp=%u max_rx_agg=%u\n",
            pubsta->deflink.ht_cap.ampdu_factor, pubsta->deflink.ht_cap.ampdu_density, pubsta->deflink.vht_cap.cap,
            u32_get_bits(pubsta->deflink.vht_cap.cap, IEEE80211_VHT_CAP_MAX_A_MPDU_LENGTH_EXPONENT_MASK),
            pubsta->max_rx_aggregation_subframes);
    fprintf(stderr,
            "host: TXDIAG rtw sta bw=%u rate_id=%u rssi_level=%u "
            "ra_mask=0x%016llx vht=%d sgi=%d txrx_1ss=%d fix_rate=%u "
            "nss=%u ra_bit_rate=%u desc_rate=%u",
            (unsigned int)rsi->bw_mode, rsi->rate_id, rsi->rssi_level, (unsigned long long)rsi->ra_mask,
            rsi->vht_enable, rsi->sgi_enable, rtwdev != NULL ? rtwdev->hal.txrx_1ss : 0,
            rtwdev != NULL ? rtwdev->dm_info.fix_rate : 0u, rtwdev != NULL ? rtwdev->efuse.hw_cap.nss : 0u,
            rsi->ra_report.bit_rate, rsi->ra_report.desc_rate);
    host_diag_rate("txrate", &rsi->ra_report.txrate);
    fprintf(stderr, "\n");
    fprintf(stderr,
            "host: TXDIAG ps hw_ps=%d vif_ps=%d uapsd=0x%x max_sp=%u "
            "assoc=%d\n",
            (local->hw.conf.flags & IEEE80211_CONF_PS) != 0u, vif->cfg.ps, pubsta->uapsd_queues, pubsta->max_sp,
            vif->cfg.assoc);

    /* AP-side receive (AP -> station) view. */
    rxrate = READ_ONCE(sta->deflink.rx_stats.last_rate);
    rxbytes = u64_stats_read(&sta->deflink.rx_stats.bytes);
    host_diag_decode_rx_rate(rxrate, rxbuf, sizeof(rxbuf));
    fprintf(stderr,
            "host: TXDIAG rx pkt=%lu bytes=%llu avg_bpkt=%llu drop=%lu "
            "frag=%lu dup=%lu sig=%d chains=0x%x enc=%u (%s) msdu0=%llu\n",
            sta->deflink.rx_stats.packets, rxbytes,
            sta->deflink.rx_stats.packets != 0ul ? rxbytes / sta->deflink.rx_stats.packets : 0ull,
            sta->deflink.rx_stats.dropped, sta->deflink.rx_stats.fragments, sta->deflink.rx_stats.num_duplicates,
            sta->deflink.rx_stats.last_signal, sta->deflink.rx_stats.chains, rxrate, rxbuf,
            (unsigned long long)u64_stats_read(&sta->deflink.rx_stats.msdu[0]));

    /* Station transmit (station -> AP) view. */
    txrate = sta->deflink.tx_stats.last_rate;
    memset(&txri, 0, sizeof(txri));
    sta_set_rate_info_tx(sta, &txrate, &txri);
    fprintf(stderr,
            "host: TXDIAG tx pkt0=%llu bytes0=%llu retry=%lu failed=%lu "
            "last_ack=%lu ack_sig=%d ack_filled=%d msdu0=%llu "
            "msdu_retry0=%llu msdu_fail0=%llu",
            (unsigned long long)sta->deflink.tx_stats.packets[0], (unsigned long long)sta->deflink.tx_stats.bytes[0],
            sta->deflink.status_stats.retry_count, sta->deflink.status_stats.retry_failed,
            sta->deflink.status_stats.last_ack, sta->deflink.status_stats.last_ack_signal,
            sta->deflink.status_stats.ack_signal_filled, (unsigned long long)sta->deflink.tx_stats.msdu[0],
            (unsigned long long)sta->deflink.status_stats.msdu_retries[0],
            (unsigned long long)sta->deflink.status_stats.msdu_failed[0]);
    host_diag_rate("rate0", &txri);
    fprintf(stderr, "\n");

    /* TX BA (TID 0 is the only session the host arms) and RX BA state. */
    for (tid = 0u; tid < IEEE80211_NUM_TIDS; tid++) {
        struct tid_ampdu_tx *tid_tx = READ_ONCE(sta->ampdu_mlme.tid_tx[tid]);
        struct tid_ampdu_tx *starting = READ_ONCE(sta->ampdu_mlme.tid_start_tx[tid]);

        if (tid_tx == NULL && starting == NULL && !test_bit(tid, sta->ampdu_mlme.agg_session_valid))
            continue;
        fprintf(stderr,
                "host: TXDIAG ba tid=%u tx=%p start=%p state=0x%lx "
                "oper=%d want_start=%d want_stop=%d stopping=%d "
                "sent_addba=%d start_cb=%d stop_cb=%d pending=%u "
                "buf=%u ssn=%u timeout=%u bar=%d fail_ssn=%u "
                "addba_req=%u last_req=%lu rx_valid=%d rx=%p token=%u\n",
                tid, (void *)tid_tx, (void *)starting, tid_tx != NULL ? tid_tx->state : 0ul,
                tid_tx != NULL ? test_bit(HT_AGG_STATE_OPERATIONAL, &tid_tx->state) : 0,
                tid_tx != NULL ? test_bit(HT_AGG_STATE_WANT_START, &tid_tx->state) : 0,
                tid_tx != NULL ? test_bit(HT_AGG_STATE_WANT_STOP, &tid_tx->state) : 0,
                tid_tx != NULL ? test_bit(HT_AGG_STATE_STOPPING, &tid_tx->state) : 0,
                tid_tx != NULL ? test_bit(HT_AGG_STATE_SENT_ADDBA, &tid_tx->state) : 0,
                tid_tx != NULL ? test_bit(HT_AGG_STATE_START_CB, &tid_tx->state) : 0,
                tid_tx != NULL ? test_bit(HT_AGG_STATE_STOP_CB, &tid_tx->state) : 0,
                tid_tx != NULL ? tid_tx->pending.qlen : 0u, tid_tx != NULL ? tid_tx->buf_size : 0u,
                tid_tx != NULL ? tid_tx->ssn : 0u, tid_tx != NULL ? tid_tx->timeout : 0u,
                tid_tx != NULL ? tid_tx->bar_pending : 0, tid_tx != NULL ? tid_tx->failed_bar_ssn : 0u,
                sta->ampdu_mlme.addba_req_num[tid], sta->ampdu_mlme.last_addba_req_time[tid],
                test_bit(tid, sta->ampdu_mlme.agg_session_valid), (void *)READ_ONCE(sta->ampdu_mlme.tid_rx[tid]),
                sta->ampdu_mlme.tid_rx_token[tid]);
    }

    /* mac80211 per-queue stop reasons (hw queue index -> AC/STA queue). */
    for (q = 0u; q < IEEE80211_MAX_QUEUES; q++) {
        unsigned long mask = READ_ONCE(local->queue_stop_reasons[q]);

        if (mask == 0ul)
            continue;
        any_qstop = 1;
        fprintf(stderr, "host: TXDIAG qstop q=%u mask=0x%lx", q, mask);
        for (reason = 0u; reason < IEEE80211_QUEUE_STOP_REASONS; reason++) {
            int cnt = local->q_stop_reasons[q][reason];

            if (cnt == 0)
                continue;
            fprintf(stderr, " %s=%d", reason < sizeof(qstop_names) / sizeof(qstop_names[0]) ? qstop_names[reason] : "?",
                    cnt);
        }
        fprintf(stderr, "\n");
    }
    if (any_qstop == 0)
        fprintf(stderr, "host: TXDIAG qstop none\n");

    /* TXQ state: station per-TID queues plus the vif queues. */
    for (tid = 0u; tid <= IEEE80211_NUM_TIDS; tid++) {
        txq = READ_ONCE(sta->sta.txq[tid]);
        if (txq != NULL)
            host_diag_txq("sta", tid, txq);
    }
    host_diag_txq("vif", 0u, READ_ONCE(vif->txq));
    host_diag_txq("mgmt", 0u, READ_ONCE(vif->txq_mgmt));

    rcu_read_unlock();

    if (rtwdev != NULL)
        host_diag_rtw_radio(rtwdev);
}
