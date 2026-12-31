/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Wire protocol between wifi-host (the process that owns cfg80211/mac80211/
 * rtw88 and the TAP interface) and wpa_supplicant (the standard upstream 2.12
 * station process).
 *
 * There are three AF_UNIX SOCK_SEQPACKET sockets:
 *   - the control socket carries synchronous requests/responses for the
 *     station driver operations: init/mac, hardware modes, scan, scan
 *     results, connect, connection state, disconnect and key installation;
 *   - the event socket carries asynchronous host->supplicant notifications
 *     (scan done, association result, deauthentication);
 *   - the EAPOL socket carries 802.1X PDUs in both directions.  RX messages
 *     carry the source address and the unpacked 802.1X PDU; TX messages
 *     carry the complete Ethernet frame.
 *
 * One request is outstanding at a time per control connection, so a message
 * needs no transaction id.  The event socket is unidirectional and is read
 * by the supplicant's single-threaded eloop; the EAPOL socket is full-duplex
 * and has no per-frame acknowledgement (802.1X retransmission provides the
 * reliability).  Both sides are built from the same tree; messages carry a
 * magic and protocol version so a mismatched pair is rejected at the first
 * exchange.  Message payloads use the plain-C seam structs from
 * linux80211/hostap_drv.h and linux80211/sta_drv.h; pointers in those structs
 * (keys, IEs) are on the wire as fixed buffers plus lengths.
 */
#ifndef STA_LINK_PROTO_H
#define STA_LINK_PROTO_H

#include <stdint.h>

#include "linux80211/hostap_drv.h"
#include "linux80211/sta_drv.h"

#define STA_LINK_PROTO_MAGIC            0x57494648u /* "WIFH" */
#define STA_LINK_PROTO_VERSION          2u

#define STA_LINK_DEFAULT_CONTROL_SOCKET "/var/run/wifi-host-control.sock"
#define STA_LINK_DEFAULT_EVENT_SOCKET   "/var/run/wifi-host-event.sock"
#define STA_LINK_DEFAULT_EAPOL_SOCKET   "/var/run/wifi-host-eapol.sock"

/* sizeof(sockaddr_un.sun_path) minus its terminating NUL; both Linux and
 * FreeBSD are at least this large. */
#define STA_LINK_PATH_MAX               104u

#define STA_LINK_MAX_MSG                8192u
#define STA_LINK_MAX_SSID               32u
#define STA_LINK_MAX_IE                 1024u
#define STA_LINK_MAX_KEY                32u
#define STA_LINK_MAX_SEQ                32u
#define STA_LINK_MAX_MODES              3u
#define STA_LINK_MAX_EAPOL              2048u

enum sta_link_req_type {
    STA_LINK_REQ_INIT = 1,
    STA_LINK_REQ_GET_MODES,
    STA_LINK_REQ_SCAN,
    STA_LINK_REQ_CONNECT,
    STA_LINK_REQ_CONNECTED,
    STA_LINK_REQ_DISCONNECT,
    STA_LINK_REQ_SET_KEY,
    STA_LINK_REQ_DEL_KEY,
    STA_LINK_REQ_READY,
    STA_LINK_REQ_SCAN_RESULTS_COUNT,
    STA_LINK_REQ_SCAN_RESULTS_GET,
};

#define STA_LINK_RESPONSE_BIT 0x8000u

/*
 * The control message header.  `status` is 0 on success or a negative errno
 * on failure; the request side leaves it 0.  `len` is the payload length in
 * bytes and must equal the datagram length minus sizeof(this header).
 */
struct sta_link_msg {
    uint32_t magic;
    uint16_t version;
    uint16_t type;
    int32_t status;
    uint32_t len;
};

/* Asynchronous host->supplicant notifications on the event socket. */
enum sta_link_event_type {
    STA_LINK_EVT_SCAN_DONE = 1,
    STA_LINK_EVT_ASSOC,
    STA_LINK_EVT_ASSOC_REJECT,
    STA_LINK_EVT_DISCONNECT,
};

struct sta_link_event {
    uint32_t magic;
    uint16_t type;
    uint16_t reserved;
    int32_t status;  /* aborted / association status */
    uint32_t reason; /* deauthentication reason code */
    uint8_t locally_generated;
    uint8_t timed_out;
    uint8_t bssid[6];
};

/* INIT: bind the client to the interface the host has already opened. */
struct sta_link_init_req {
    uint32_t ifname_len;
    char ifname[17];
};

struct sta_link_init_resp {
    uint8_t mac[6];
};

/* GET_MODES: the same information as lkpi_hostap_drv_modes(). */
struct sta_link_modes_resp {
    uint32_t count;
    struct lkpi_hostap_mode modes[STA_LINK_MAX_MODES];
};

struct sta_link_scan_req {
    uint32_t ssid_len;
    uint32_t freq_mhz;
    char ssid[STA_LINK_MAX_SSID];
};

struct sta_link_bss_resp {
    uint32_t ie_len;
    struct lkpi_sta_bss bss;
    uint8_t ie[STA_LINK_MAX_IE];
};

/* SCAN_RESULTS_COUNT: number of BSS entries currently in the scan table. */
struct sta_link_scan_results_count_resp {
    uint32_t count;
};

/* SCAN_RESULTS_GET: fetch one BSS by current table index. */
struct sta_link_scan_results_get_req {
    uint32_t index;
};

struct sta_link_connect_req {
    uint32_t ssid_len;
    uint32_t freq_mhz;
    uint8_t has_bssid;
    uint8_t privacy;
    uint32_t ie_len;
    uint8_t bssid[6];
    char ssid[STA_LINK_MAX_SSID];
    uint8_t ie[STA_LINK_MAX_IE];
};

struct sta_link_connected_resp {
    int32_t connected;
    uint8_t bssid[6];
};

struct sta_link_disconnect_req {
    uint32_t reason;
};

struct sta_link_key_req {
    int32_t key_idx;
    uint32_t cipher;
    uint32_t key_len;
    uint32_t seq_len;
    int32_t pairwise;
    int32_t default_key;
    uint8_t has_addr;
    uint8_t has_seq;
    uint8_t addr[6];
    uint8_t key[STA_LINK_MAX_KEY];
    uint8_t seq[STA_LINK_MAX_SEQ];
};

struct sta_link_del_key_req {
    int32_t key_idx;
    uint8_t has_addr;
    uint8_t addr[6];
};

/*
 * EAPOL data messages.  RX goes host -> supplicant and carries the source
 * address plus one 802.1X PDU (no Ethernet header).  TX goes supplicant ->
 * host with the complete Ethernet frame.
 */
enum sta_link_eapol_type {
    STA_LINK_EAPOL_RX = 1,
    STA_LINK_EAPOL_TX,
};

struct sta_link_eapol_hdr {
    uint32_t magic;
    uint16_t type;
    uint16_t reserved;
    uint32_t len;
    uint8_t src[6];
};

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(struct sta_link_msg) + sizeof(struct sta_link_modes_resp) <= STA_LINK_MAX_MSG,
               "GET_MODES response exceeds the control message limit");
_Static_assert(sizeof(struct sta_link_msg) + sizeof(struct sta_link_connect_req) <= STA_LINK_MAX_MSG,
               "CONNECT request exceeds the control message limit");
_Static_assert(sizeof(struct sta_link_msg) + sizeof(struct sta_link_bss_resp) <= STA_LINK_MAX_MSG,
               "scan-result response exceeds the control message limit");
_Static_assert(sizeof(struct sta_link_eapol_hdr) + STA_LINK_MAX_EAPOL <= STA_LINK_MAX_MSG,
               "EAPOL message exceeds the socket message limit");
#endif

#endif /* STA_LINK_PROTO_H */
