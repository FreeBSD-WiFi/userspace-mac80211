#!/bin/sh
# SPDX-License-Identifier: BSD-3-Clause
#
# One-shot, network-independent A/B cutover.
#
# Run detached as root.  It stops the legacy wifi_station service, starts the
# wifi_ab manager on the committed A release, requests a trial of B, and
# keeps the legacy service as the last-resort fallback if the manager or A
# cannot be brought up.  The legacy service remains enabled in rc.conf as a
# boot fallback; it skips starting when the manager pid is alive.
#
set -u

ROOT=/root/userspace_wifi
RUN=/var/run/wifi_ab
CTL=/usr/local/sbin/wifi-abctl
PY=/usr/local/bin/python3
RESULT="$RUN/cutover.result"
SYSCTL_OLD_SERVICE=wifi_station
SYSCTL_NEW_SERVICE=wifi_ab

A=${1:?usage: cutover.sh A_RELEASE B_RELEASE}
B=${2:?usage: cutover.sh A_RELEASE B_RELEASE}

say() {
    printf '%s cutover: %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*"
}

status_field() {
    [ -r "$RUN/status.json" ] || return 0
    "$PY" - "$RUN/status.json" "$1" 2>/dev/null <<'PY'
import json, sys
try:
    value = json.load(open(sys.argv[1], encoding="utf-8"))
    for part in sys.argv[2].split("."):
        value = value[part]
    if isinstance(value, bool):
        print("true" if value else "false")
    elif value is None:
        print("")
    else:
        print(value)
except Exception:
    pass
PY
}

manager_alive() {
    for f in "$RUN/manager.super.pid" "$RUN/manager.pid"; do
        [ -s "$f" ] || continue
        p=$(cat "$f" 2>/dev/null)
        [ -n "$p" ] || continue
        kill -0 "$p" 2>/dev/null && return 0
    done
    return 1
}

wait_manager_a() {
    # manager start includes driver load and station association.
    i=0
    while [ "$i" -lt 240 ]; do
        phase=$(status_field phase)
        active=$(status_field active)
        if [ "$phase" = stable ] && [ "$active" = "$A" ]; then
            return 0
        fi
        if ! manager_alive; then
            return 1
        fi
        sleep 1
        i=$((i + 1))
    done
    return 1
}

wait_trial_started() {
    i=0
    while [ "$i" -lt 90 ]; do
        phase=$(status_field phase)
        if [ "$phase" = trial ]; then
            return 0
        fi
        result=$(status_field last_request_result)
        case "$result" in
            "trial failed"*|"rejected"*)
                say "trial not started: $result"
                return 2
                ;;
        esac
        if ! manager_alive; then
            return 1
        fi
        sleep 1
        i=$((i + 1))
    done
    return 1
}

wait_trial_finished() {
    i=0
    while [ "$i" -lt 900 ]; do
        phase=$(status_field phase)
        if [ "$phase" = stable ] || [ "$phase" = degraded ]; then
            return 0
        fi
        if ! manager_alive; then
            return 1
        fi
        sleep 1
        i=$((i + 1))
    done
    return 1
}

fallback_legacy() {
    why=$1
    say "falling back to legacy wifi_station: $why"
    service "$SYSCTL_NEW_SERVICE" stop >/dev/null 2>&1 || true
    sleep 2
    if service "$SYSCTL_OLD_SERVICE" start; then
        /usr/sbin/sysrc "$SYSCTL_NEW_SERVICE"_enable=NO >/dev/null 2>&1 || true
        /usr/sbin/sysrc "$SYSCTL_OLD_SERVICE"_enable=YES >/dev/null 2>&1 || true
        echo "result=legacy-fallback-A release=$A reason=$why time=$(date '+%Y-%m-%d %H:%M:%S')" > "$RESULT"
        say "legacy wifi_station started; in-flight update did not commit"
        exit 1
    fi
    echo "result=legacy-start-failed release=$A reason=$why time=$(date '+%Y-%m-%d %H:%M:%S')" > "$RESULT"
    say "legacy wifi_station also failed to start"
    exit 2
}

finish_manager() {
    result=$1
    say "$result"
    /usr/sbin/sysrc "$SYSCTL_NEW_SERVICE"_enable=YES >/dev/null 2>&1 || true
    /usr/sbin/sysrc "$SYSCTL_OLD_SERVICE"_enable=YES >/dev/null 2>&1 || true
    echo "result=$result release_A=$A release_B=$B time=$(date '+%Y-%m-%d %H:%M:%S')" > "$RESULT"
    exit 0
}

say "starting cutover A=$A B=$B"
mkdir -p "$RUN" "$ROOT/logs/ab" "$ROOT/coredumps"
chmod 700 "$RUN" "$ROOT/logs/ab" "$ROOT/coredumps"
rm -f "$RUN/status.json" "$RUN/cutover.result"

# Validate B without stopping the working legacy station.  --init-only opens
# no radio; it only initializes LinuxKPI, loads the driver shared object and
# checks its configuration.
if ! "$CTL" check "$B" --preflight; then
    say "B preflight failed; the running station was not touched"
    echo "result=preflight-failed release_B=$B time=$(date '+%Y-%m-%d %H:%M:%S')" > "$RESULT"
    exit 2
fi
if ! "$CTL" check "$A"; then
    say "A release validation failed; the running station was not touched"
    echo "result=A-check-failed release_A=$A time=$(date '+%Y-%m-%d %H:%M:%S')" > "$RESULT"
    exit 2
fi

say "stopping legacy wifi_station"
if ! service "$SYSCTL_OLD_SERVICE" stop; then
    say "legacy wifi_station stop failed"
    echo "result=legacy-stop-failed release_A=$A time=$(date '+%Y-%m-%d %H:%M:%S')" > "$RESULT"
    exit 2
fi
sleep 2

say "starting wifi_ab manager on A=$A"
if ! service -E "$SYSCTL_NEW_SERVICE"_enable=YES "$SYSCTL_NEW_SERVICE" start; then
    fallback_legacy "manager start command failed"
fi

if ! wait_manager_a; then
    fallback_legacy "manager did not bring up A=$A"
fi
say "manager is running A=$A"

say "requesting trial of B=$B"
if ! "$CTL" trial "$B" --delay 0; then
    fallback_legacy "could not queue B trial"
fi

wait_trial_started
started=$?
if [ "$started" -eq 2 ]; then
    # The manager rejected B (or A was considered unhealthy) but is still
    # running A.  Keep the new manager: it is the safer supervisor now.
    finish_manager "trial-not-started-A-retained"
elif [ "$started" -ne 0 ]; then
    fallback_legacy "manager did not start the B trial"
fi

say "B trial started"
if ! wait_trial_finished; then
    fallback_legacy "B trial did not finish"
fi

phase=$(status_field phase)
active=$(status_field active)
last_good=$(status_field last_good)
if [ "$phase" = degraded ]; then
    fallback_legacy "B trial left the manager degraded"
fi
if [ "$phase" != stable ] || [ -z "$active" ]; then
    fallback_legacy "manager ended without an active release (phase=$phase active=$active)"
fi
if [ "$active" = "$B" ] && [ "$last_good" = "$B" ]; then
    finish_manager "committed-B"
fi
if [ "$active" = "$A" ]; then
    finish_manager "rolled-back-A"
fi
fallback_legacy "unexpected final state active=$active last_good=$last_good"
