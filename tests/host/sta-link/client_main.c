/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Client half of the Unix-socket station link regression.  It starts the fake
 * wifi-host process, then drives the real supplicant-side link client through
 * the driver operations, the asynchronous event channel, the EAPOL data path
 * and the link-ready handshake.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "sta_link_client.h"
#include "sta_link_proto.h"
#include "test_link.h"

static uint64_t now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void sleep_ms(unsigned int ms)
{
    struct timespec ts;

    ts.tv_sec = ms / 1000u;
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR)
        ;
}

static int wait_readable(int fd, unsigned int timeout_ms)
{
    struct pollfd pfd;
    int rc;

    memset(&pfd, 0, sizeof(pfd));
    pfd.fd = fd;
    pfd.events = POLLIN;
    do {
        rc = poll(&pfd, 1, (int)timeout_ms);
    } while (rc < 0 && errno == EINTR);
    if (rc <= 0)
        return -ETIMEDOUT;
    return 0;
}

static int expect_event(uint16_t type, struct sta_link_event *out)
{
    struct sta_link_event ev;
    int rc;

    if (wait_readable(lkpi_sta_link_event_fd(), 3000u) != 0)
        return -ETIMEDOUT;
    memset(&ev, 0, sizeof(ev));
    rc = lkpi_sta_link_read_event(&ev);
    if (rc != 1)
        return rc < 0 ? rc : -ECONNRESET;
    if (ev.type != type)
        return -EPROTO;
    if (out != NULL)
        *out = ev;
    return 0;
}

int main(int argc, char **argv)
{
    char dir[] = "/tmp/sta-link-test-XXXXXX";
    char control_path[STA_LINK_PATH_MAX] = "";
    char event_path[STA_LINK_PATH_MAX] = "";
    char eapol_path[STA_LINK_PATH_MAX] = "";
    struct lkpi_hostap_mode modes[3];
    struct sta_link_event ev;
    unsigned char mac[6];
    unsigned char src[6];
    unsigned char pdu[STA_LINK_MAX_EAPOL];
    size_t pdu_len = 0;
    struct lkpi_sta_bss bss;
    unsigned char ie[STA_LINK_MAX_IE];
    unsigned int ie_len = 0;
    struct lkpi_sta_connect connect;
    struct lkpi_hostap_key key;
    uint64_t deadline;
    pid_t child = -1;
    int status = 0;
    int test_ok = 1;
    int link_open = 0;
    int n;
    int i;

    if (argc != 2) {
        fprintf(stderr, "sta-link-test: usage: %s SERVER_BIN\n", argv[0]);
        return 2;
    }
    (void)signal(SIGPIPE, SIG_IGN);
    if (mkdtemp(dir) == NULL) {
        fprintf(stderr, "sta-link-test: mkdtemp: %s\n", strerror(errno));
        return 1;
    }
    if (snprintf(control_path, sizeof(control_path), "%s/control.sock", dir) >= (int)sizeof(control_path) ||
        snprintf(event_path, sizeof(event_path), "%s/event.sock", dir) >= (int)sizeof(event_path) ||
        snprintf(eapol_path, sizeof(eapol_path), "%s/eapol.sock", dir) >= (int)sizeof(eapol_path)) {
        fprintf(stderr, "sta-link-test: socket path too long\n");
        test_ok = 0;
        goto cleanup;
    }

    child = fork();
    if (child < 0) {
        fprintf(stderr, "sta-link-test: fork: %s\n", strerror(errno));
        test_ok = 0;
        goto cleanup;
    }
    if (child == 0) {
        execl(argv[1], argv[1], control_path, event_path, eapol_path, (char *)NULL);
        fprintf(stderr, "sta-link-test: exec %s: %s\n", argv[1], strerror(errno));
        _exit(127);
    }

    deadline = now_ms() + 5000u;
    while (access(control_path, F_OK) != 0 || access(event_path, F_OK) != 0 || access(eapol_path, F_OK) != 0) {
        if (now_ms() >= deadline) {
            fprintf(stderr, "sta-link-test: server sockets did not appear\n");
            test_ok = 0;
            goto cleanup;
        }
        if (waitpid(child, &status, WNOHANG) == child) {
            fprintf(stderr, "sta-link-test: server exited early status=%d\n", status);
            child = -1;
            test_ok = 0;
            goto cleanup;
        }
        sleep_ms(20u);
    }

    deadline = now_ms() + 3000u;
    for (;;) {
        if (lkpi_sta_link_open(control_path, event_path, eapol_path) == 0) {
            link_open = 1;
            break;
        }
        if (now_ms() >= deadline) {
            fprintf(stderr, "sta-link-test: cannot open the station link: %s\n", strerror(errno));
            test_ok = 0;
            goto cleanup;
        }
        sleep_ms(50u);
    }
    if (!lkpi_sta_link_alive()) {
        fprintf(stderr, "sta-link-test: link not alive after open\n");
        test_ok = 0;
        goto cleanup;
    }
    if (lkpi_hostap_drv_open("wl0") != 0) {
        fprintf(stderr, "sta-link-test: INIT/open failed\n");
        test_ok = 0;
        goto cleanup;
    }
    if (lkpi_hostap_drv_mac() == NULL || memcmp(lkpi_hostap_drv_mac(), test_mac, 6) != 0 ||
        lkpi_sta_drv_mac(mac) != 0 || memcmp(mac, test_mac, 6) != 0) {
        fprintf(stderr, "sta-link-test: MAC mismatch\n");
        test_ok = 0;
        goto cleanup;
    }
    n = lkpi_hostap_drv_modes(modes, 3);
    if (n != 1 || modes[0].mode != LKPI_HOSTAP_MODE_11G || modes[0].num_channels != 1 ||
        modes[0].channels[0].chan != 5 || modes[0].channels[0].freq != (int)TEST_FREQ || modes[0].num_rates != 1 ||
        modes[0].rates[0] != 10) {
        fprintf(stderr, "sta-link-test: modes mismatch n=%d\n", n);
        test_ok = 0;
        goto cleanup;
    }

    if (lkpi_sta_drv_scan(TEST_SSID, TEST_SSID_LEN, TEST_FREQ) != 0) {
        fprintf(stderr, "sta-link-test: scan failed\n");
        test_ok = 0;
        goto cleanup;
    }
    if (expect_event(STA_LINK_EVT_SCAN_DONE, &ev) != 0 || ev.status != 0) {
        fprintf(stderr, "sta-link-test: scan-done event mismatch\n");
        test_ok = 0;
        goto cleanup;
    }
    if (lkpi_sta_drv_scan_results_count() != 1) {
        fprintf(stderr, "sta-link-test: scan result count mismatch\n");
        test_ok = 0;
        goto cleanup;
    }
    memset(&bss, 0, sizeof(bss));
    if (lkpi_sta_drv_scan_results_get(0, &bss, ie, sizeof(ie), &ie_len) != 0 || memcmp(bss.bssid, test_bssid, 6) != 0 ||
        bss.freq != (int)TEST_FREQ || bss.signal != -42 || bss.beacon_int != 100 || bss.capability != 0x0411 ||
        ie_len != sizeof(test_ie) || memcmp(ie, test_ie, sizeof(test_ie)) != 0 ||
        lkpi_sta_drv_scan_results_get(1, &bss, ie, sizeof(ie), &ie_len) != -ENOENT) {
        fprintf(stderr, "sta-link-test: scan result mismatch\n");
        test_ok = 0;
        goto cleanup;
    }

    memset(&connect, 0, sizeof(connect));
    connect.ssid = TEST_SSID;
    connect.ssid_len = TEST_SSID_LEN;
    connect.bssid = test_bssid;
    connect.freq_mhz = TEST_FREQ;
    connect.ie = test_ie;
    connect.ie_len = sizeof(test_ie);
    connect.privacy = 1;
    if (lkpi_sta_drv_connect(&connect) != 0) {
        fprintf(stderr, "sta-link-test: connect failed\n");
        test_ok = 0;
        goto cleanup;
    }
    if (expect_event(STA_LINK_EVT_ASSOC, &ev) != 0 || ev.status != 0 || memcmp(ev.bssid, test_bssid, 6) != 0) {
        fprintf(stderr, "sta-link-test: association event mismatch\n");
        test_ok = 0;
        goto cleanup;
    }
    memset(mac, 0, sizeof(mac));
    if (lkpi_sta_drv_connected(mac) != 1 || memcmp(mac, test_bssid, 6) != 0) {
        fprintf(stderr, "sta-link-test: connected result mismatch\n");
        test_ok = 0;
        goto cleanup;
    }
    memset(&key, 0, sizeof(key));
    key.addr = test_bssid;
    key.key_idx = 0;
    key.cipher = TEST_KEY_CIPHER;
    key.key = test_key;
    key.key_len = sizeof(test_key);
    key.seq = test_seq;
    key.seq_len = sizeof(test_seq);
    key.pairwise = 1;
    if (lkpi_hostap_drv_set_key(&key) != 0 || lkpi_hostap_drv_del_key(test_bssid, 0) != 0) {
        fprintf(stderr, "sta-link-test: key operations failed\n");
        test_ok = 0;
        goto cleanup;
    }

    if (wait_readable(lkpi_sta_link_eapol_fd(), 3000u) != 0) {
        fprintf(stderr, "sta-link-test: EAPOL RX not delivered\n");
        test_ok = 0;
        goto cleanup;
    }
    memset(src, 0, sizeof(src));
    memset(pdu, 0, sizeof(pdu));
    if (lkpi_sta_link_read_eapol(src, pdu, sizeof(pdu), &pdu_len) != 1 || memcmp(src, test_rx_src, 6) != 0 ||
        pdu_len != sizeof(test_rx_pdu) || memcmp(pdu, test_rx_pdu, sizeof(test_rx_pdu)) != 0) {
        fprintf(stderr, "sta-link-test: EAPOL RX payload mismatch\n");
        test_ok = 0;
        goto cleanup;
    }
    if (lkpi_sta_link_eapol_tx(test_tx_frame, sizeof(test_tx_frame)) != 0) {
        fprintf(stderr, "sta-link-test: EAPOL TX failed\n");
        test_ok = 0;
        goto cleanup;
    }
    if (lkpi_sta_link_send_ready() != 0) {
        fprintf(stderr, "sta-link-test: READY failed\n");
        test_ok = 0;
        goto cleanup;
    }
    if (lkpi_sta_drv_disconnect(3) != 0) {
        fprintf(stderr, "sta-link-test: disconnect failed\n");
        test_ok = 0;
        goto cleanup;
    }
    if (expect_event(STA_LINK_EVT_DISCONNECT, &ev) != 0 || ev.reason != 3u || ev.locally_generated != 1u ||
        memcmp(ev.bssid, test_bssid, 6) != 0) {
        fprintf(stderr, "sta-link-test: disconnect event mismatch\n");
        test_ok = 0;
        goto cleanup;
    }
    if (!lkpi_sta_link_alive()) {
        fprintf(stderr, "sta-link-test: link died unexpectedly\n");
        test_ok = 0;
        goto cleanup;
    }
    lkpi_sta_link_close();
    link_open = 0;

    /*
	 * Session 2: reconnect while the host is still running.  A new client
	 * only has to reach READY; the server must accept it after tearing down
	 * the first client's event/EAPOL/control connections.
	 */
    deadline = now_ms() + 3000u;
    for (;;) {
        if (lkpi_sta_link_open(control_path, event_path, eapol_path) == 0) {
            link_open = 1;
            break;
        }
        if (now_ms() >= deadline) {
            fprintf(stderr, "sta-link-test: cannot reconnect: %s\n", strerror(errno));
            test_ok = 0;
            goto cleanup;
        }
        sleep_ms(50u);
    }
    if (lkpi_sta_link_send_ready() != 0) {
        fprintf(stderr, "sta-link-test: second READY failed\n");
        test_ok = 0;
        goto cleanup;
    }
    lkpi_sta_link_close();
    link_open = 0;

    deadline = now_ms() + 10000u;
    for (;;) {
        pid_t w = waitpid(child, &status, WNOHANG);

        if (w == child)
            break;
        if (w < 0) {
            fprintf(stderr, "sta-link-test: waitpid: %s\n", strerror(errno));
            child = -1;
            test_ok = 0;
            goto cleanup;
        }
        if (now_ms() >= deadline) {
            fprintf(stderr, "sta-link-test: server did not exit\n");
            test_ok = 0;
            goto cleanup;
        }
        sleep_ms(20u);
    }
    child = -1;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "sta-link-test: server failed status=%d\n", status);
        test_ok = 0;
        goto cleanup;
    }

cleanup:
    if (link_open)
        lkpi_sta_link_close();
    if (child > 0) {
        (void)kill(child, SIGTERM);
        for (i = 0; i < 100; i++) {
            if (waitpid(child, &status, WNOHANG) == child)
                break;
            sleep_ms(20u);
        }
    }
    (void)unlink(control_path);
    (void)unlink(event_path);
    (void)unlink(eapol_path);
    (void)rmdir(dir);
    if (test_ok)
        printf("sta-link-test: PASS\n");
    return test_ok ? 0 : 1;
}
