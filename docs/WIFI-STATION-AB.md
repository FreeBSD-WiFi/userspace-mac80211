# Userspace Wi-Fi station A/B update runbook

This runbook covers the first-party A/B supervisor for the FreeBSD host
station.  It is deployment documentation, not a description of the wireless
protocol stack.  The manager and its helper scripts live under
[`deploy/freebsd/wifi-station-ab/`](../deploy/freebsd/wifi-station-ab/).

## Scope and constraints

- The station has one USB radio and one TAP.  Only one `wifi-host` can own the
  radio, so a version switch is necessarily a short outage.  A/B means two
  installed releases and an automatic rollback, not active/active operation.
- The only management path is normally the Wi-Fi station itself (directly or
  through Tailscale).  The switch must therefore be performed by a local
  manager that does not depend on the network, and the invoking shell may be
  disconnected before the switch completes.
- A/B health checks cover process startup, association, TAP, DHCP, the default
  route and the default gateway.  They do not prove that the original
  long-running LED symptom stays fixed.  Keep A as the fallback and observe B
  after the network trial.
- Do not perform the first migration to the manager without a local console or
  another out-of-band path.  The automatic fallbacks reduce this risk but do
  not replace local recovery.

## Current deployment and the two supervisors

The historical station service is
`/usr/local/etc/rc.d/wifi_station`.  It used separate `daemon(8) -r`
supervisors for `wifi-host`, `wpa_supplicant`, `dhclient` and a five-minute
gateway watchdog.  The watchdog killed the station processes and relied on
`daemon(8)` to restart the same version; that is not an A/B rollback.

The new service is `/usr/local/etc/rc.d/wifi_ab`.  It starts one
`wifi-ab-manager` under `daemon(8) -r`; the manager directly starts and stops
`wifi-host`, `wpa_supplicant` and `dhclient` for the selected release.  The
components are not independently supervised, so a failed trial cannot be
silently restarted as B.

Both services can remain enabled.  `wifi_ab` is ordered before `wifi_station`.
The legacy service skips its start when the manager is alive, and refuses to
stop while the manager is active.  If the manager is not available at boot,
the legacy service is the last-resort A bootstrap.  The legacy service was
backed up under
`/root/userspace_wifi/backups/pre-ab-20270101-140056/` before the guards were
installed.

## Release layout

Releases are immutable directories under `/root/userspace_wifi/releases/`.
A release is not edited while it is active or while it is the fallback.

```text
/root/userspace_wifi/releases/A-20261230/
    bin/wifi-host
    bin/wpa_supplicant
    bin/wpa_cli
    etc/wpa_supplicant.conf
    firmware/rtw88/
    release.json
    MANIFEST.sha256
```

The new shared-driver layout additionally has `bin/drivers/rtw88.so`; the
manager has no separate driver argument and relies on the host's default
`<exe-dir>/drivers` lookup.  The old A binary predates the shared-driver
layout and is kept in the same log/state scheme.

The manager verifies the manifest, required files, executable bits, the
configuration and firmware path, and the driver file when a release declares
one.  The `--preflight` check runs `wifi-host --init-only`, which initializes
LinuxKPI and loads the driver shared object without opening the radio; it is
safe while the old station is still running and must pass before the switch.

`A` is never written during an update.  The manager keeps the current release
and the previous release; deploy a later version into a new release directory
instead of overwriting either one.  The existing
`/root/userspace_wifi/backups/` tree contains scripts, not a full A binary
snapshot.

Use the staging helper to build a release and its manifest:

```sh
/usr/local/bin/python3 /root/userspace_wifi/ab/make-release.py \
    --root /root/userspace_wifi --id B-20270101 \
    --wifi-host build/freebsd-host/wifi-host \
    --wpa-supplicant build/freebsd-host/wpa_supplicant \
    --wpa-cli build/freebsd-host/wpa_cli \
    --config /root/userspace_wifi/wpa_supplicant.conf \
    --firmware /root/userspace_wifi/firmware/rtw88 \
    --driver-dir build/freebsd-host/drivers
```

## State and transitions

The manager state is `/var/db/wifi_ab/state.json`; runtime status is
`/var/run/wifi_ab/status.json`.  State is written before any process is
stopped and always uses a temporary file plus an atomic rename.

Important fields:

- `last_good`: the committed release used for normal starts and boot.
- `previous`: the other installed fallback.
- `active`: the release whose processes the manager currently owns.
- `candidate`: the trial release, only while the phase is `trial`.
- `bad`: releases that failed a trial or a stable rollback and must not be
  auto-retried.
- `generation`: increments at state transitions.

Phases:

- `stable`: the active release is `last_good`.
- `trial`: B is being tested; `last_good` remains A until commit.
- `rollback`: the manager is stopping the failed release and starting the
  fallback.
- `degraded`: both start attempts failed; retry the committed release with
  backoff and do not oscillate.

A trial request is only accepted while `stable` and when the active release is
`last_good`.  Before stopping A the manager checks A's full health, including
the gateway probe.  It writes `trial` state, stops A, starts B, and observes B
for a bounded trial period.  Success commits B and leaves A as `previous`.
Failure stops B, starts A, and marks B bad only when the fallback passes the
probe; a simultaneous upstream outage is not blamed on B.

The timing defaults live in `/root/userspace_wifi/ab/config.json`:

- host start, association and DHCP: 60 seconds each;
- trial: 180 seconds, probe every 5 seconds, 3 consecutive failures;
- stable monitoring: probe every 60 seconds, 3 consecutive failures;
- manager stop grace per component: 5 seconds.

## Health and failure policy

Startup requires the three host sockets, `wpa_state=COMPLETED`, the TAP, an
IPv4 address and a default route through the TAP.  Monitoring additionally
pings the default gateway.  A gateway-only failure with a healthy link is
recorded; the trial still rolls back because A was verified before the trial.
A stable failure on B triggers rollback to A when A is available and not
marked bad; otherwise the manager restarts the active release in place, with
backoff, and reports `degraded`.

Boot rules:

- A normal start uses `last_good`.
- A state left in `trial` means an uncommitted trial was interrupted; the
  manager reverts to `last_good` and never boots the candidate.
- If `last_good` cannot start, the manager tries `previous` once and marks the
  failed release bad only after the fallback succeeds.
- The legacy service remains a boot fallback when the manager is not alive.

## Local control

`/usr/local/sbin/wifi-abctl` is root-only and does not use the network.

```sh
wifi-abctl status
wifi-abctl status --json
wifi-abctl check B-20270101
wifi-abctl check B-20270101 --preflight
wifi-abctl trial B-20270101 --delay 60
wifi-abctl rollback
wifi-abctl reset-bad B-20270101
```

`trial` writes a root-only request; the manager owns the operation and
continues it after the caller disconnects.  `--delay` schedules it with the
manager.  A pending request is discarded when the manager restarts, so an
uncommitted trial is never silently resumed after a reboot.

Logs:

- manager: `/root/userspace_wifi/logs/ab/manager.log`;
- per-component: `/root/userspace_wifi/logs/ab/<release>/<component>.log`;
- manager daemon stderr: `/root/userspace_wifi/logs/ab/manager.stderr`;
- cutover result: `/var/run/wifi_ab/cutover.result`.

## First cutover for this change

At the time of the first cutover the committed release was `A-20261230` (the
pre-fix deployment) and the candidate was `B-20270101` (the new host build
carrying the LinuxKPI timer and LED fixes).  The operation record below notes
the result.  The cutover is implemented by
[`cutover.sh`](../deploy/freebsd/wifi-station-ab/cutover.sh) and must be run
detached as root.  It:

1. validates A and preflights B with `--init-only` without stopping the
   current station;
2. stops the legacy `wifi_station` service;
3. starts the new manager and waits for A to become active and healthy;
4. requests a B trial and waits for commit or rollback;
5. leaves the manager running on A if B fails, or on B after commit;
6. falls back to the legacy service and disables the new service if the
   manager or A cannot become healthy.

The following command is run from an existing session; the daemonized script
continues if the session is disconnected:

```sh
/usr/sbin/daemon -o /root/userspace_wifi/logs/ab/cutover.log \
    /bin/sh /root/userspace_wifi/ab/cutover.sh A-20261230 B-20270101
```

The first migration from the legacy service to the manager is itself a short
outage; it is not hitless.  The legacy service remains enabled as the boot
fallback after success.  The manager is enabled with
`sysrc wifi_ab_enable=YES`.  Do not interrupt the cutover with a manual
service command; its local state and logs are authoritative.

If the manager or A fails, the cutover script stops the manager, cleans its
children and sockets, starts the legacy service, disables `wifi_ab` and writes
`result=legacy-fallback-A` to `/var/run/wifi_ab/cutover.result`.  If B fails
the trial while A succeeds, the manager stays active on A, B is marked bad and
the result is `result=rolled-back-A`.  The successful result is
`result=committed-B`.

### Operation record, 2027-01-01

The first cutover completed from the existing session at 14:04:51 and ran
detached through the network interruption.  The legacy service was stopped,
the manager brought up A at 14:05:17, and the B trial ran from 14:05:19 to
14:08:35.  B passed the three-minute trial and was committed.  The resulting
state was:

```text
phase=stable
active=last_good=B-20270101
previous=A-20261230
bad=-
```

The manager owns the running `wifi-host`, `wpa_supplicant` and `dhclient`
from `B-20270101`; the default route is via `uwifi0` and the gateway probe is
healthy.  Both `wifi_ab_enable` and `wifi_station_enable` are `YES`: the
legacy service is retained as the boot-time fallback and reports
`wifi_station: delegated to the wifi_ab manager`.  The pre-cutover checks
(`check A`, `check B`, `check B --preflight`) passed while the old service was
running, and the manager's fake-component tests covered start, trial commit,
trial rollback, stale-boot rollback and failed-start rollback.  Those tests
were run from the deployment preparation shell; the manager's state file and
logs remain the on-host record of the live cutover.

The three-minute A/B trial validates station startup and networking, not the
long-running LED symptom.  The B release carries the LinuxKPI timer and LED
fixes; A remains installed and selectable with `wifi-abctl rollback` or a
future `wifi_ab` state change.

## Limits and recovery

- The switch is not hitless.
- The manager cannot detect a network-neutral regression such as the original
  LED lockup.  That needs a separate health signal or manual observation.
- The legacy watchdog remains part of the legacy fallback only; it does not
  run while the manager is active.
- If both the manager and the legacy service fail, local console access is
  required.  Keep the legacy service script and the A release untouched.
- The legacy boot guard tests whether the manager process is alive, not
  whether the manager currently has a healthy station.  A manager that stays
  alive but cannot start either release therefore does not release the
  legacy fallback automatically.  From a local console, recover with:

  ```sh
  service wifi_ab stop
  service wifi_station start
  ```

  The legacy service starts only after the manager pid files are removed.
- Do not delete A until a later release has been committed and deliberately
  accepted.  The manager keeps one previous fallback for rollback.
