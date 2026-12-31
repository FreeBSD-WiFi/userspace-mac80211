/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * End-to-end regression for the standard station architecture:
 *
 *   fake wifi-host  <-- control/event/EAPOL Unix sockets -->  wpa_supplicant
 *                                                                  ^
 *                                                             wpa_cli
 *
 * The fake host links the real station-link server and replaces only the
 * cfg80211 seam.  The real wpa_supplicant and wpa_cli binaries are run with a
 * real wpa_supplicant.conf, the standard Unix ctrl_iface and the driver_param
 * socket paths.  Async scan-done/association events bring the open network to
 * COMPLETED; a remote deauthentication injected with SIGUSR1 exercises the
 * asynchronous disconnect path; wpa_cli commands exercise the standard
 * control and configuration interfaces.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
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

#include "sta_link_proto.h"
#include "test_wpa.h"

#define TEST_IFNAME          "wpasta0"
#define TEST_CTRL_TIMEOUT_MS 15000u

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

static int run_cli(const char *cli, const char *ctrl_dir, const char *ifname, const char *command, char *out,
                   size_t outlen, int *exit_status)
{
    char cmd[1024];
    char buf[512];
    FILE *pipe;
    size_t used = 0;
    int status;

    if (out != NULL && outlen != 0u)
        out[0] = '\0';
    if (snprintf(cmd, sizeof(cmd), "%s -p %s -i %s %s 2>&1", cli, ctrl_dir, ifname, command) >= (int)sizeof(cmd))
        return -1;
    pipe = popen(cmd, "r");
    if (pipe == NULL)
        return -1;
    for (;;) {
        size_t n = fread(buf, 1, sizeof(buf), pipe);

        if (n == 0u)
            break;
        if (out != NULL && outlen != 0u && used + 1u < outlen) {
            size_t copy = n;

            if (copy > outlen - used - 1u)
                copy = outlen - used - 1u;
            memcpy(out + used, buf, copy);
            used += copy;
            out[used] = '\0';
        }
    }
    status = pclose(pipe);
    if (exit_status != NULL)
        *exit_status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return 0;
}

static void dump_log(const char *label, const char *path)
{
    FILE *f = fopen(path, "r");
    char buf[4096];
    size_t n;

    fprintf(stderr, "--- %s (%s) ---\n", label, path);
    if (f == NULL) {
        fprintf(stderr, "cannot open: %s\n", strerror(errno));
        return;
    }
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0u)
        (void)fwrite(buf, 1, n, stderr);
    fclose(f);
}

static void stop_child(pid_t *pid)
{
    int status;
    int i;

    if (pid == NULL || *pid <= 0)
        return;
    (void)kill(*pid, SIGTERM);
    for (i = 0; i < 60; i++) {
        if (waitpid(*pid, &status, WNOHANG) == *pid) {
            *pid = -1;
            return;
        }
        sleep_ms(50u);
    }
    (void)kill(*pid, SIGKILL);
    (void)waitpid(*pid, &status, 0);
    *pid = -1;
}

static int wait_for_path(const char *path, unsigned int timeout_ms, pid_t *host_pid)
{
    uint64_t deadline = now_ms() + timeout_ms;

    for (;;) {
        int status;

        if (access(path, F_OK) == 0)
            return 0;
        if (host_pid != NULL && *host_pid > 0 && waitpid(*host_pid, &status, WNOHANG) == *host_pid) {
            *host_pid = -1;
            return -2;
        }
        if (now_ms() >= deadline)
            return -1;
        sleep_ms(20u);
    }
}

static int wait_for_status(const char *cli, const char *ctrl_dir, const char *ifname, const char *needle, int present,
                           unsigned int timeout_ms, pid_t *supp_pid, char *last, size_t lastlen)
{
    uint64_t deadline = now_ms() + timeout_ms;
    char out[4096];

    for (;;) {
        int status;
        int rc;

        if (supp_pid != NULL && *supp_pid > 0 && waitpid(*supp_pid, &status, WNOHANG) == *supp_pid) {
            *supp_pid = -1;
            return -2;
        }
        rc = run_cli(cli, ctrl_dir, ifname, "status", out, sizeof(out), NULL);
        if (last != NULL && lastlen != 0u) {
            if (rc == 0)
                (void)snprintf(last, lastlen, "%s", out);
            else
                (void)snprintf(last, lastlen, "<wpa_cli status failed>");
        }
        if (rc == 0 && ((strstr(out, needle) != NULL) != 0) == (present != 0))
            return 0;
        if (now_ms() >= deadline)
            return -1;
        sleep_ms(100u);
    }
}

static int write_config(const char *path, const char *ctrl_dir, const char *control, const char *event,
                        const char *eapol)
{
    FILE *f = fopen(path, "w");

    if (f == NULL)
        return -1;
    if (fprintf(f,
                "ctrl_interface=%s\n"
                "update_config=1\n"
                "driver_param=control=%s event=%s eapol=%s\n"
                "network={\n"
                "\tssid=\"%s\"\n"
                "\tkey_mgmt=NONE\n"
                "}\n",
                ctrl_dir, control, event, eapol, TEST_SSID) < 0) {
        fclose(f);
        return -1;
    }
    if (fclose(f) != 0)
        return -1;
    return 0;
}

static pid_t spawn_process(const char *path, char *const argv[], const char *log_path)
{
    pid_t pid = fork();

    if (pid < 0)
        return -1;
    if (pid == 0) {
        int fd = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);

        if (fd >= 0) {
            (void)dup2(fd, STDOUT_FILENO);
            (void)dup2(fd, STDERR_FILENO);
            if (fd > STDERR_FILENO)
                (void)close(fd);
        }
        execv(path, argv);
        fprintf(stderr, "exec %s: %s\n", path, strerror(errno));
        _exit(127);
    }
    return pid;
}

static int run_cli_checked(const char *cli, const char *ctrl_dir, const char *ifname, const char *command, char *out,
                           size_t outlen, int *test_ok)
{
    if (run_cli(cli, ctrl_dir, ifname, command, out, outlen, NULL) == 0)
        return 1;
    fprintf(stderr, "wpa-standard-test: wpa_cli %s could not run\n", command);
    *test_ok = 0;
    return 0;
}

static int contains(const char *label, const char *out, const char *needle, int *test_ok)
{
    if (strstr(out, needle) != NULL)
        return 1;
    fprintf(stderr, "wpa-standard-test: %s: missing '%s'\n  output: %s\n", label, needle, out);
    *test_ok = 0;
    return 0;
}

int main(int argc, char **argv)
{
    char dir[] = "/tmp/wpa-standard-test-XXXXXX";
    char ctrl_dir[512];
    char ctrl_socket[600];
    char config_path[600];
    char fake_log[600];
    char sup_log[600];
    char control_path[STA_LINK_PATH_MAX] = "";
    char event_path[STA_LINK_PATH_MAX] = "";
    char eapol_path[STA_LINK_PATH_MAX] = "";
    char out[4096];
    char status[4096];
    char *fake_argv[5];
    char *sup_argv[12];
    pid_t fake_pid = -1;
    pid_t supp_pid = -1;
    int test_ok = 1;
    int rc;

    if (argc != 4) {
        fprintf(stderr,
                "wpa-standard-test: usage: %s FAKE_HOST WPA_SUPPLICANT "
                "WPA_CLI\n",
                argv[0]);
        return 2;
    }
    (void)signal(SIGPIPE, SIG_IGN);
    if (mkdtemp(dir) == NULL) {
        fprintf(stderr, "wpa-standard-test: mkdtemp: %s\n", strerror(errno));
        return 1;
    }
    if (snprintf(ctrl_dir, sizeof(ctrl_dir), "%s/ctrl", dir) >= (int)sizeof(ctrl_dir) ||
        snprintf(ctrl_socket, sizeof(ctrl_socket), "%s/%s", ctrl_dir, TEST_IFNAME) >= (int)sizeof(ctrl_socket) ||
        snprintf(config_path, sizeof(config_path), "%s/wpa.conf", dir) >= (int)sizeof(config_path) ||
        snprintf(fake_log, sizeof(fake_log), "%s/fake-host.log", dir) >= (int)sizeof(fake_log) ||
        snprintf(sup_log, sizeof(sup_log), "%s/wpa_supplicant.log", dir) >= (int)sizeof(sup_log) ||
        snprintf(control_path, sizeof(control_path), "%s/control.sock", dir) >= (int)sizeof(control_path) ||
        snprintf(event_path, sizeof(event_path), "%s/event.sock", dir) >= (int)sizeof(event_path) ||
        snprintf(eapol_path, sizeof(eapol_path), "%s/eapol.sock", dir) >= (int)sizeof(eapol_path)) {
        fprintf(stderr, "wpa-standard-test: paths too long\n");
        test_ok = 0;
        goto cleanup;
    }
    if (mkdir(ctrl_dir, 0700) != 0) {
        fprintf(stderr, "wpa-standard-test: mkdir %s: %s\n", ctrl_dir, strerror(errno));
        test_ok = 0;
        goto cleanup;
    }
    if (write_config(config_path, ctrl_dir, control_path, event_path, eapol_path) != 0) {
        fprintf(stderr, "wpa-standard-test: write config: %s\n", strerror(errno));
        test_ok = 0;
        goto cleanup;
    }

    fake_argv[0] = argv[1];
    fake_argv[1] = control_path;
    fake_argv[2] = event_path;
    fake_argv[3] = eapol_path;
    fake_argv[4] = NULL;
    fake_pid = spawn_process(argv[1], fake_argv, fake_log);
    if (fake_pid < 0) {
        fprintf(stderr, "wpa-standard-test: spawn fake host: %s\n", strerror(errno));
        test_ok = 0;
        goto cleanup;
    }
    if (wait_for_path(control_path, 3000u, &fake_pid) != 0 || wait_for_path(event_path, 3000u, &fake_pid) != 0 ||
        wait_for_path(eapol_path, 3000u, &fake_pid) != 0) {
        fprintf(stderr, "wpa-standard-test: fake host sockets did not appear\n");
        test_ok = 0;
        goto cleanup;
    }

    sup_argv[0] = argv[2];
    sup_argv[1] = "-i";
    sup_argv[2] = (char *)TEST_IFNAME;
    sup_argv[3] = "-c";
    sup_argv[4] = config_path;
    sup_argv[5] = "-D";
    sup_argv[6] = "lkpi";
    sup_argv[7] = "-d";
    sup_argv[8] = "-t";
    sup_argv[9] = NULL;
    supp_pid = spawn_process(argv[2], sup_argv, sup_log);
    if (supp_pid < 0) {
        fprintf(stderr, "wpa-standard-test: spawn wpa_supplicant: %s\n", strerror(errno));
        test_ok = 0;
        goto cleanup;
    }

    rc = wait_for_status(argv[3], ctrl_dir, TEST_IFNAME, "wpa_state=COMPLETED", 1, TEST_CTRL_TIMEOUT_MS, &supp_pid,
                         status, sizeof(status));
    if (rc != 0) {
        fprintf(stderr,
                "wpa-standard-test: connection did not reach COMPLETED: "
                "%d\n  last status: %s\n",
                rc, status);
        test_ok = 0;
        goto cleanup;
    }
    if (!run_cli_checked(argv[3], ctrl_dir, TEST_IFNAME, "status", out, sizeof(out), &test_ok) ||
        !contains("status", out, "ssid=" TEST_SSID, &test_ok) ||
        !contains("status", out, "freq=" TEST_FREQ_STR, &test_ok))
        goto cleanup;

    if (!run_cli_checked(argv[3], ctrl_dir, TEST_IFNAME, "ping", out, sizeof(out), &test_ok) ||
        !contains("ping", out, "PONG", &test_ok))
        goto cleanup;
    if (!run_cli_checked(argv[3], ctrl_dir, TEST_IFNAME, "list_networks", out, sizeof(out), &test_ok) ||
        !contains("list_networks", out, TEST_SSID, &test_ok))
        goto cleanup;
    if (!run_cli_checked(argv[3], ctrl_dir, TEST_IFNAME, "get_network 0 ssid", out, sizeof(out), &test_ok) ||
        !contains("get_network ssid", out, TEST_SSID, &test_ok))
        goto cleanup;
    if (!run_cli_checked(argv[3], ctrl_dir, TEST_IFNAME, "get_network 0 key_mgmt", out, sizeof(out), &test_ok) ||
        !contains("get_network key_mgmt", out, "NONE", &test_ok))
        goto cleanup;
    if (!run_cli_checked(argv[3], ctrl_dir, TEST_IFNAME, "scan_results", out, sizeof(out), &test_ok) ||
        !contains("scan_results", out, TEST_SSID, &test_ok) ||
        !contains("scan_results", out, "02:aa:bb:cc:dd:ee", &test_ok))
        goto cleanup;

    /* Local disconnect through the standard control interface. */
    if (!run_cli_checked(argv[3], ctrl_dir, TEST_IFNAME, "disconnect", out, sizeof(out), &test_ok) ||
        !contains("disconnect", out, "OK", &test_ok))
        goto cleanup;
    rc = wait_for_status(argv[3], ctrl_dir, TEST_IFNAME, "wpa_state=DISCONNECTED", 1, 5000u, &supp_pid, status,
                         sizeof(status));
    if (rc != 0) {
        fprintf(stderr,
                "wpa-standard-test: local disconnect failed: %d\n"
                "  last status: %s\n",
                rc, status);
        test_ok = 0;
        goto cleanup;
    }
    if (!run_cli_checked(argv[3], ctrl_dir, TEST_IFNAME, "reconnect", out, sizeof(out), &test_ok) ||
        !contains("reconnect", out, "OK", &test_ok))
        goto cleanup;
    rc = wait_for_status(argv[3], ctrl_dir, TEST_IFNAME, "wpa_state=COMPLETED", 1, TEST_CTRL_TIMEOUT_MS, &supp_pid,
                         status, sizeof(status));
    if (rc != 0) {
        fprintf(stderr,
                "wpa-standard-test: local reconnect failed: %d\n"
                "  last status: %s\n",
                rc, status);
        test_ok = 0;
        goto cleanup;
    }

    /* Remote deauthentication injected by the fake host. */
    if (kill(fake_pid, SIGUSR1) != 0) {
        fprintf(stderr, "wpa-standard-test: kill SIGUSR1: %s\n", strerror(errno));
        test_ok = 0;
        goto cleanup;
    }
    rc = wait_for_status(argv[3], ctrl_dir, TEST_IFNAME, "wpa_state=COMPLETED", 0, 5000u, &supp_pid, status,
                         sizeof(status));
    if (rc != 0) {
        fprintf(stderr,
                "wpa-standard-test: remote disconnect was not processed: "
                "%d\n  last status: %s\n",
                rc, status);
        test_ok = 0;
        goto cleanup;
    }
    if (kill(fake_pid, SIGUSR2) != 0) {
        fprintf(stderr, "wpa-standard-test: kill SIGUSR2: %s\n", strerror(errno));
        test_ok = 0;
        goto cleanup;
    }
    if (!run_cli_checked(argv[3], ctrl_dir, TEST_IFNAME, "reconnect", out, sizeof(out), &test_ok) ||
        !contains("reconnect", out, "OK", &test_ok))
        goto cleanup;
    rc = wait_for_status(argv[3], ctrl_dir, TEST_IFNAME, "wpa_state=COMPLETED", 1, TEST_CTRL_TIMEOUT_MS, &supp_pid,
                         status, sizeof(status));
    if (rc != 0) {
        fprintf(stderr,
                "wpa-standard-test: reconnect after remote disconnect "
                "failed: %d\n  last status: %s\n",
                rc, status);
        test_ok = 0;
        goto cleanup;
    }

    if (!run_cli_checked(argv[3], ctrl_dir, TEST_IFNAME, "save_config", out, sizeof(out), &test_ok) ||
        !contains("save_config", out, "OK", &test_ok))
        goto cleanup;

cleanup:
    if (!test_ok) {
        dump_log("fake host", fake_log);
        dump_log("wpa_supplicant", sup_log);
    }
    stop_child(&supp_pid);
    stop_child(&fake_pid);
    (void)unlink(config_path);
    (void)unlink(ctrl_socket);
    (void)unlink(control_path);
    (void)unlink(event_path);
    (void)unlink(eapol_path);
    (void)unlink(fake_log);
    (void)unlink(sup_log);
    (void)rmdir(ctrl_dir);
    (void)rmdir(dir);
    if (test_ok)
        printf("wpa-standard-test: PASS\n");
    return test_ok ? 0 : 1;
}
