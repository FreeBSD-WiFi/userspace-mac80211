/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file   rtl8189fs_view.h
 * @brief  Plain-C, read-only view of the RTL8189FS vendor driver's own
 *         counters and AP station table for the first-party cases.
 *
 * The structures are shared with the GPL helper in
 * linux-wireless/vendor/rtl8189fs/ports/rtos/ (the helper includes this
 * header), so a BSD-3 application or port never has to include a GPL header.
 * The getters below are weak: an image without the rtl8189fs helper gets
 * valid=0 and must not treat zeros as driver evidence.
 */
#ifndef LINUX80211_RTL8189FS_VIEW_H
#define LINUX80211_RTL8189FS_VIEW_H

struct rtl8189f_diag {
	unsigned int recv_free;
	unsigned int recvbuf_free;
	unsigned int rx_fifo;
	unsigned int txbuf_free;
	unsigned int txframe_free;
	unsigned int tx_oqt_free;
	unsigned int tx_oqt_max;
	unsigned int tx_pg_hi;
	unsigned int tx_pg_mid;
	unsigned int tx_pg_lo;
	unsigned int tx_pg_pub;
	unsigned int cmd_issued;
	unsigned int cmd_done;
	unsigned int rx_pkts;
	unsigned int rx_bytes;
	unsigned int rx_drops;
	unsigned int rx_dbg_drop;
	unsigned int rx_dbg_ampdu_drop;
	unsigned int rx_icv_err;
	unsigned int rx_crc_err;
	unsigned int rx_dbg_ampdu_loss;
	unsigned int rx_dbg_ampdu_forced;
	unsigned int rx_dbg_ampdu_win_shift;
	unsigned long tx_bytes;
	unsigned long tx_pkts;
	unsigned long tx_drop;
	unsigned int ld_num_tx_ok;
	unsigned int ld_num_rx_ok;
	unsigned int b_busy_traffic;
	unsigned int b_higher_busy_tx;
	unsigned int sdio_hisr;
	unsigned int sdio_himr;
	/* The peer station as the driver's own rate control sees it (station
	 * role: the AP peer; AP role: the linked client). */
	unsigned int peer_valid;
	unsigned int peer_curr_tx_rate;
	unsigned int peer_curr_rx_rate;
	unsigned int peer_curr_tx_bw;
	unsigned int peer_curr_retry_ratio;
	unsigned int peer_sgi;
	unsigned int peer_rate_id;
	/* AP-peer RX A-MPDU reorder state (the AP's TX BA for the TCP ACKs). */
	unsigned int peer_reorder_enable_mask;
	unsigned int peer_reorder_pending_tid0;
	unsigned int peer_reorder_pending_total;
	unsigned int peer_reorder_indicate_seq;
	unsigned int peer_reorder_wsize_b;
	unsigned int peer_reorder_wend_b;
	unsigned int peer_reorder_waiting;
	unsigned int valid;
};

#define RTL8189F_AP_STA_MAX	4u

struct rtl8189f_ap_sta {
	unsigned char	mac[6];
	unsigned int	aid;
	unsigned int	mac_id;
	unsigned int	state;
	unsigned int	flags;
	unsigned int	rate_id;
	unsigned int	cur_rate;
	unsigned int	cur_bw;
	unsigned int	bw_mode;
	unsigned int	sgi;
	unsigned int	rx_data_pkts;
	unsigned int	tx_pkts;
	unsigned int	tx_bytes;
};

struct rtl8189f_ap_diag {
	unsigned int	valid;
	unsigned int	fwstate;
	unsigned int	ap_state;
	unsigned int	bstart_bss;
	unsigned int	cur_channel;
	unsigned int	bcn_interval;
	unsigned int	nr_ap_if;
	unsigned int	nr_sta;
	unsigned int	tx_pkts;
	unsigned int	tx_bytes;
	unsigned int	rx_pkts;
	unsigned int	rx_bytes;
	struct rtl8189f_ap_sta sta[RTL8189F_AP_STA_MAX];
};

struct rtl8189f_sec_diag {
	unsigned int valid;
	unsigned int binstall_grpkey;
	unsigned int grp_keyid;
	unsigned int grp_privacy;
	unsigned int ndis_authtype;
	unsigned int ndis_encrypt;
	unsigned int hw_decrypted;
	unsigned int ap_sta_present;
	unsigned int ap_sta_pairwise;
	unsigned int ap_sta_privacy;
};

/* Filled from the vendor driver's own records; return 0 when the helper is
 * linked and the driver is present, negative when it is absent.  `out` is
 * zeroed on failure. */
int lkpi_rtl8189fs_diag_get(struct rtl8189f_diag *out);
int lkpi_rtl8189fs_ap_diag_get(struct rtl8189f_ap_diag *out);
int lkpi_rtl8189fs_sec_diag_get(struct rtl8189f_sec_diag *out);

#endif /* LINUX80211_RTL8189FS_VIEW_H */
