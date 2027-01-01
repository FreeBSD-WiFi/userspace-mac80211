#!/usr/local/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
#
# A/B release manager for the userspace Wi-Fi station.
#
# The manager owns the service processes for exactly one release at a time.
# A is the last committed release and is never modified; B is a candidate that
# is started, probed and either committed or rolled back.  The state file is
# written before any process is stopped, so an interrupted trial always boots
# the committed release.

import argparse
import fcntl
import hashlib
import json
import logging
import os
import re
import resource
import signal
import subprocess
import sys
import time
from pathlib import Path

VERSION = "1"

DEFAULT_CONFIG = {
    "tap": "uwifi0",
    "chip": "rtl8822bu",
    "host_start_timeout": 60,
    "assoc_timeout": 60,
    "dhcp_timeout": 60,
    "trial_seconds": 180,
    "trial_probe_interval": 5,
    "trial_fail_limit": 3,
    "stable_probe_interval": 60,
    "stable_fail_limit": 3,
    "shutdown_timeout": 10,
    "restart_backoff": 30,
    "ifconfig": "/sbin/ifconfig",
    "route": "/sbin/route",
    "ping": "/sbin/ping",
    "dhclient": "/sbin/dhclient",
    "ps": "/bin/ps",
    "wpa_ctrl_dir": "/var/run/wpa_supplicant",
    "control_socket": "/var/run/wifi-host-control.sock",
    "event_socket": "/var/run/wifi-host-event.sock",
    "eapol_socket": "/var/run/wifi-host-eapol.sock",
    "old_pid_dir": "/var/run/wifi_station",
}

HOST = "wifi-host"
SUPPLICANT = "wpa_supplicant"
CLIENT = "dhclient"
COMPONENT_NAMES = (CLIENT, SUPPLICANT, HOST)
STOP_ORDER = (CLIENT, SUPPLICANT, HOST)


def now_iso():
    return time.strftime("%Y-%m-%dT%H:%M:%S%z", time.localtime())


def atomic_write_json(path, value):
    path = Path(path)
    tmp = path.with_name(path.name + ".tmp." + str(os.getpid()))
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(value, f, indent=2, sort_keys=True)
        f.write("\n")
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)


def read_json(path, default=None):
    try:
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def under(directory, relative):
    """Resolve a release-relative path and refuse escapes."""
    base = Path(directory).resolve()
    path = (base / relative).resolve()
    try:
        path.relative_to(base)
    except ValueError:
        raise ValueError("release path escapes its directory: %s" % relative)
    return path


class Release:
    def __init__(self, root, release_id, config):
        self.root = Path(root)
        self.release_id = release_id
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", release_id):
            raise ValueError("invalid release id %r" % release_id)
        self.directory = self.root / "releases" / release_id
        self.config = config
        self.meta = read_json(self.directory / "release.json")
        if not isinstance(self.meta, dict):
            raise ValueError("missing or invalid release.json")
        if self.meta.get("id") not in (None, release_id):
            raise ValueError("release.json id does not match directory")
        self.host = under(self.directory, self.meta.get("host", "bin/wifi-host"))
        self.supplicant = under(self.directory, self.meta.get("supplicant", "bin/wpa_supplicant"))
        self.wpa_cli = under(self.directory, self.meta.get("wpa_cli", "bin/wpa_cli"))
        self.wpa_conf = under(self.directory, self.meta["wpa_conf"])
        self.fw_dir = under(self.directory, self.meta["fw_dir"])
        self.driver_dir = None
        if self.meta.get("driver_dir"):
            self.driver_dir = under(self.directory, self.meta["driver_dir"])
        self.manifest = self.directory / "MANIFEST.sha256"

    def validate(self, preflight=False, config=None):
        config = config or self.config
        errors = []
        for label, path in (("host", self.host), ("wpa_supplicant", self.supplicant),
                            ("wpa_cli", self.wpa_cli), ("wpa_conf", self.wpa_conf),
                            ("firmware", self.fw_dir), ("manifest", self.manifest)):
            if not path.exists():
                errors.append("%s missing: %s" % (label, path))
            elif label != "firmware" and label != "manifest" and path.is_file():
                if not os.access(path, os.X_OK) and label in ("host", "wpa_supplicant", "wpa_cli"):
                    errors.append("%s is not executable: %s" % (label, path))
        if self.driver_dir is not None and not self.driver_dir.is_dir():
            errors.append("driver_dir missing: %s" % self.driver_dir)
        if self.driver_dir is not None:
            driver = self.driver_dir / "rtw88.so"
            if not driver.is_file():
                errors.append("driver missing: %s" % driver)
        if not errors:
            errors.extend(self._validate_manifest())
        if not errors and preflight:
            try:
                result = subprocess.run(
                    [str(self.host), "--init-only", "--chip", config["chip"],
                     "--fw-dir", str(self.fw_dir)],
                    cwd=str(config["_coredumps"]), stdin=subprocess.DEVNULL,
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                    text=True, timeout=30)
                if result.returncode != 0:
                    tail = (result.stdout or "")[-1000:].strip()
                    errors.append("init-only failed (%d): %s" % (result.returncode, tail))
            except (OSError, subprocess.TimeoutExpired) as exc:
                errors.append("init-only failed: %s" % exc)
        return errors

    def _validate_manifest(self):
        errors = []
        try:
            lines = self.manifest.read_text(encoding="utf-8").splitlines()
        except OSError as exc:
            return ["cannot read manifest: %s" % exc]
        seen = set()
        for line in lines:
            line = line.strip()
            if not line:
                continue
            parts = line.split(None, 1)
            if len(parts) != 2:
                errors.append("bad manifest line: %s" % line)
                continue
            digest, relative = parts
            relative = relative.lstrip("*")
            try:
                path = under(self.directory, relative)
            except ValueError as exc:
                errors.append(str(exc))
                continue
            if relative in seen:
                errors.append("duplicate manifest entry: %s" % relative)
            seen.add(relative)
            if not path.is_file():
                errors.append("manifest file missing: %s" % relative)
                continue
            try:
                actual = hashlib.sha256(path.read_bytes()).hexdigest()
            except OSError as exc:
                errors.append("cannot hash %s: %s" % (relative, exc))
                continue
            if actual != digest:
                errors.append("hash mismatch: %s" % relative)
        return errors


class Manager:
    def __init__(self, args):
        self.root = Path(args.root)
        self.state_dir = Path(args.state_dir)
        self.run_dir = Path(args.run_dir)
        self.releases_dir = self.root / "releases"
        self.log_dir = self.root / "logs" / "ab"
        self.coredumps = self.root / "coredumps"
        for path in (self.root, self.releases_dir, self.state_dir, self.run_dir,
                     self.log_dir, self.coredumps):
            path.mkdir(parents=True, exist_ok=True)
        for path in (self.state_dir, self.run_dir, self.log_dir, self.coredumps):
            try:
                os.chmod(path, 0o700)
            except OSError:
                pass
        self.config = dict(DEFAULT_CONFIG)
        local = read_json(self.root / "ab" / "config.json", {})
        if isinstance(local, dict):
            self.config.update(local)
        self.config["_coredumps"] = self.coredumps
        self.state_path = self.state_dir / "state.json"
        self.status_path = self.run_dir / "status.json"
        self.request_path = self.run_dir / "request.json"
        self.children_path = self.run_dir / "children.json"
        self.log_file = self.log_dir / "manager.log"
        self.log = logging.getLogger("wifi-ab")
        self.log.setLevel(logging.INFO)
        if not self.log.handlers:
            handler = logging.FileHandler(str(self.log_file))
            handler.setFormatter(logging.Formatter(
                "%(asctime)s %(levelname)s %(message)s"))
            self.log.addHandler(handler)
        self.log.propagate = False
        self.stop_requested = False
        self.procs = {}
        self.activity = "starting"
        self.last_health = {"link_ok": None, "probe_ok": None, "reason": "not checked"}
        self.fail_count = 0
        self.trial_fail_count = 0
        self.trial_deadline = None
        self.next_probe = 0.0
        self.pending_request = None
        self.last_request_result = None
        self.lock_fd = None
        self.state = read_json(self.state_path)
        if not isinstance(self.state, dict):
            raise SystemExit("state file missing or invalid: %s" % self.state_path)
        self.state.setdefault("phase", "stable")
        self.state.setdefault("previous", None)
        self.state.setdefault("active", None)
        self.state.setdefault("candidate", None)
        self.state.setdefault("bad", [])
        self.state.setdefault("trial_started", None)
        self.state.setdefault("generation", 0)
        self.state.setdefault("last_request_result", None)
        if not self.state.get("last_good"):
            raise SystemExit("state file has no last_good")

    # ---------------------------------------------------------------- paths
    def release(self, release_id):
        return Release(self.root, release_id, self.config)

    def _proc_name_paths(self):
        return {
            HOST: self.config["control_socket"],
            "event": self.config["event_socket"],
            "eapol": self.config["eapol_socket"],
        }

    # ---------------------------------------------------------------- logging
    def note(self, message):
        self.log.info(message)

    def warn(self, message):
        self.log.warning(message)

    # ---------------------------------------------------------------- state
    def save_state(self):
        self.state["last_request_result"] = self.last_request_result
        atomic_write_json(self.state_path, self.state)

    def write_status(self, activity=None):
        if activity is not None:
            self.activity = activity
        components = {}
        for name, rec in self.procs.items():
            proc = rec["proc"]
            components[name] = {
                "pid": proc.pid,
                "release": rec["release"],
                "running": proc.poll() is None,
            }
        status = {
            "manager_version": VERSION,
            "manager_pid": os.getpid(),
            "updated": now_iso(),
            "phase": self.state.get("phase"),
            "last_good": self.state.get("last_good"),
            "previous": self.state.get("previous"),
            "active": self.state.get("active"),
            "candidate": self.state.get("candidate"),
            "bad": self.state.get("bad", []),
            "generation": self.state.get("generation", 0),
            "activity": self.activity,
            "health": self.last_health,
            "trial_remaining": (max(0, int(self.trial_deadline - time.monotonic()))
                                if self.trial_deadline else None),
            "components": components,
            "last_request_result": self.last_request_result,
        }
        atomic_write_json(self.status_path, status)

    # ---------------------------------------------------------------- process helpers
    def _run(self, args, timeout=10, cwd=None):
        try:
            return subprocess.run(
                args, cwd=str(cwd or self.coredumps), stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                timeout=timeout)
        except (OSError, subprocess.TimeoutExpired) as exc:
            self.warn("command failed %s: %s" % (args, exc))
            return None

    def _tap_exists(self):
        result = self._run([self.config["ifconfig"], self.config["tap"]], timeout=5)
        return result is not None and result.returncode == 0

    def _tap_ipv4(self):
        result = self._run([self.config["ifconfig"], self.config["tap"]], timeout=5)
        if result is None or result.returncode != 0:
            return None
        match = re.search(r"\binet\s+(\d+\.\d+\.\d+\.\d+)\b", result.stdout)
        return match.group(1) if match else None

    def _default_route(self):
        result = self._run([self.config["route"], "-n", "get", "default"], timeout=5)
        if result is None or result.returncode != 0:
            return None, None
        interface = None
        gateway = None
        for line in result.stdout.splitlines():
            m = re.match(r"\s*interface:\s*(\S+)", line)
            if m:
                interface = m.group(1)
            m = re.match(r"\s*gateway:\s*(\S+)", line)
            if m:
                gateway = m.group(1)
        return interface, gateway

    def _wpa_state(self, release_id):
        rel = self.release(release_id)
        result = self._run([
            str(rel.wpa_cli), "-i", self.config["tap"],
            "-p", self.config["wpa_ctrl_dir"], "status",
        ], timeout=8)
        if result is None or result.returncode != 0:
            return None
        for line in result.stdout.splitlines():
            if line.startswith("wpa_state="):
                return line.split("=", 1)[1].strip()
        return None

    def _probe(self, gateway):
        if not gateway:
            return False
        result = self._run([
            self.config["ping"], "-c", "2", "-W", "2", "-t", "5", gateway,
        ], timeout=10)
        return result is not None and result.returncode == 0

    def _component_exit(self):
        for name, rec in self.procs.items():
            proc = rec["proc"]
            if proc.poll() is not None:
                return name, proc.returncode
        return None

    def _children_json(self):
        return {
            name: {"pid": rec["proc"].pid, "release": rec["release"], "pgid": rec["proc"].pid}
            for name, rec in self.procs.items()
        }

    def _write_children(self):
        atomic_write_json(self.children_path, {"components": self._children_json()})

    def _spawn(self, name, release_id, args):
        log_path = self.log_dir / release_id
        log_path.mkdir(parents=True, exist_ok=True)
        os.chmod(log_path, 0o700)
        log_file = self.log_dir / release_id / (name + ".log")
        log = open(log_file, "a", encoding="utf-8", buffering=1)
        log.write("\n--- %s start %s %s ---\n" % (now_iso(), release_id, " ".join(args)))
        env = os.environ.copy()
        env["PATH"] = "/sbin:/usr/sbin:/bin:/usr/bin:/usr/local/sbin:/usr/local/bin"
        proc = subprocess.Popen(
            args, cwd=str(self.coredumps), stdin=subprocess.DEVNULL,
            stdout=log, stderr=subprocess.STDOUT, start_new_session=True,
            close_fds=True, env=env)
        self.procs[name] = {"proc": proc, "log": log, "release": release_id}
        self._write_children()
        self.note("started %s release=%s pid=%d" % (name, release_id, proc.pid))
        return proc

    def _signal_proc(self, proc, sig):
        try:
            os.killpg(proc.pid, sig)
        except (ProcessLookupError, PermissionError):
            try:
                proc.send_signal(sig)
            except ProcessLookupError:
                pass

    def _stop_one(self, name):
        rec = self.procs.get(name)
        if rec is None:
            return
        proc = rec["proc"]
        if proc.poll() is None:
            self._signal_proc(proc, signal.SIGTERM)
            try:
                proc.wait(timeout=self.config["shutdown_timeout"])
            except subprocess.TimeoutExpired:
                self.warn("component %s did not exit; killing" % name)
                self._signal_proc(proc, signal.SIGKILL)
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    pass
        try:
            rec["log"].close()
        except OSError:
            pass
        self.note("stopped %s release=%s" % (name, rec["release"]))
        del self.procs[name]
        self._write_children()

    def stop_active(self):
        for name in STOP_ORDER:
            self._stop_one(name)
        self.procs.clear()
        try:
            self.children_path.unlink()
        except FileNotFoundError:
            pass
        self._clean_runtime()

    def _clean_runtime(self):
        for path in (
            self.config["control_socket"], self.config["event_socket"],
            self.config["eapol_socket"],
            str(Path(self.config["wpa_ctrl_dir"]) / self.config["tap"]),
        ):
            try:
                os.unlink(path)
            except FileNotFoundError:
                pass
            except OSError as exc:
                self.warn("cannot remove %s: %s" % (path, exc))
        if self._tap_exists():
            (self._run([self.config["ifconfig"], self.config["tap"], "destroy"], timeout=5))
        interface, _gateway = self._default_route()
        if interface == self.config["tap"]:
            (self._run([self.config["route"], "delete", "default"], timeout=5))

    # ---------------------------------------------------------------- health
    def check_link(self, release_id):
        if not self.procs:
            return False, "no managed processes", None
        exit_info = self._component_exit()
        if exit_info is not None:
            return False, "component %s exited rc=%s" % exit_info, None
        for label in ("control_socket", "event_socket", "eapol_socket"):
            if not Path(self.config[label]).exists():
                return False, "missing %s" % label, None
        if not self._tap_exists():
            return False, "TAP %s is not present" % self.config["tap"], None
        state = self._wpa_state(release_id)
        if state != "COMPLETED":
            return False, "wpa_state=%s" % state, None
        if self._tap_ipv4() is None:
            return False, "no IPv4 address on %s" % self.config["tap"], None
        interface, gateway = self._default_route()
        if interface != self.config["tap"] or not gateway:
            return False, "default route is not via %s" % self.config["tap"], None
        return True, "link ok", gateway

    def check_health(self, release_id):
        link_ok, reason, gateway = self.check_link(release_id)
        self.last_health = {"link_ok": link_ok, "probe_ok": None, "reason": reason}
        if not link_ok:
            return False, reason
        probe_ok = self._probe(gateway)
        self.last_health["probe_ok"] = probe_ok
        if not probe_ok:
            self.last_health["reason"] = "gateway probe failed"
            return False, "gateway probe failed"
        return True, "healthy"

    # ---------------------------------------------------------------- start/stop
    def _old_service_running(self):
        pid_dir = Path(self.config["old_pid_dir"])
        if not pid_dir.is_dir():
            return False
        for path in pid_dir.iterdir():
            if not path.name.endswith(".pid"):
                continue
            try:
                pid = int(path.read_text().strip())
            except (OSError, ValueError):
                continue
            result = self._run([self.config["ps"], "-p", str(pid), "-o", "command="], timeout=3)
            if result is None or result.returncode != 0:
                continue
            cmd = result.stdout.strip()
            if cmd and ("wifi_station/" in cmd or "/root/userspace_wifi/wifi-host" in cmd or
                        "/root/userspace_wifi/wpa_supplicant" in cmd):
                return True
        return False

    def _kill_stale_children(self):
        data = read_json(self.children_path, {})
        components = data.get("components", {}) if isinstance(data, dict) else {}
        for name, rec in components.items():
            try:
                pid = int(rec["pid"])
                release_id = str(rec["release"])
            except (KeyError, TypeError, ValueError):
                continue
            result = self._run([self.config["ps"], "-p", str(pid), "-o", "command="], timeout=3)
            if result is None or result.returncode != 0:
                continue
            cmd = result.stdout.strip()
            if "/releases/%s/" % release_id not in cmd:
                continue
            self.warn("killing stale %s pid=%d release=%s" % (name, pid, release_id))
            try:
                os.killpg(pid, signal.SIGTERM)
            except ProcessLookupError:
                continue
            except PermissionError:
                continue
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                result = self._run([self.config["ps"], "-p", str(pid), "-o", "command="], timeout=3)
                if result is None or result.returncode != 0:
                    break
                time.sleep(0.2)
            else:
                try:
                    os.killpg(pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
        try:
            self.children_path.unlink()
        except FileNotFoundError:
            pass

    def _wait(self, predicate, timeout, activity):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.stop_requested:
                return False
            if predicate():
                return True
            exit_info = self._component_exit()
            if exit_info is not None:
                self.warn("startup failed: component %s exited rc=%s" % exit_info)
                return False
            self.write_status(activity=activity)
            time.sleep(0.25)
        return False

    def start_release(self, release_id):
        self.activity = "starting %s" % release_id
        self.write_status()
        try:
            rel = self.release(release_id)
            errors = rel.validate()
        except (ValueError, OSError) as exc:
            self.warn("release %s invalid: %s" % (release_id, exc))
            return False
        if errors:
            for error in errors:
                self.warn("release %s: %s" % (release_id, error))
            return False

        self.stop_active()
        self.write_status(activity="starting %s" % release_id)
        host_args = [str(rel.host), "--serve", "--tap", self.config["tap"],
                     "--chip", self.config["chip"], "--fw-dir", str(rel.fw_dir)]
        try:
            self._spawn(HOST, release_id, host_args)
        except OSError as exc:
            self.warn("cannot start wifi-host: %s" % exc)
            self.stop_active()
            return False

        def host_ready():
            return (Path(self.config["control_socket"]).exists() and
                    Path(self.config["event_socket"]).exists() and
                    Path(self.config["eapol_socket"]).exists())
        if not self._wait(host_ready, self.config["host_start_timeout"],
                          "waiting for %s control sockets" % host_args[0]):
            self.warn("wifi-host did not publish its sockets")
            self.stop_active()
            return False

        supp_args = [str(rel.supplicant), "-t", "-i", self.config["tap"],
                     "-D", "lkpi", "-c", str(rel.wpa_conf)]
        try:
            self._spawn(SUPPLICANT, release_id, supp_args)
        except OSError as exc:
            self.warn("cannot start wpa_supplicant: %s" % exc)
            self.stop_active()
            return False

        def assoc_ready():
            if not self._tap_exists():
                return False
            return self._wpa_state(release_id) == "COMPLETED"
        if not self._wait(assoc_ready, self.config["assoc_timeout"],
                          "waiting for association on %s" % self.config["tap"]):
            self.warn("wpa_supplicant did not complete association")
            self.stop_active()
            return False

        (self._run([self.config["ifconfig"], self.config["tap"], "fib", "0"], timeout=5))
        try:
            self._spawn(CLIENT, release_id, [self.config["dhclient"], "-d", "-n", self.config["tap"]])
        except OSError as exc:
            self.warn("cannot start dhclient: %s" % exc)
            self.stop_active()
            return False

        def dhcp_ready():
            if self._tap_ipv4() is None:
                return False
            interface, gateway = self._default_route()
            return interface == self.config["tap"] and bool(gateway)
        if not self._wait(dhcp_ready, self.config["dhcp_timeout"],
                          "waiting for DHCP on %s" % self.config["tap"]):
            self.warn("dhclient did not install an address and default route")
            self.stop_active()
            return False

        link_ok, reason, _gateway = self.check_link(release_id)
        if not link_ok:
            self.warn("post-start link check failed: %s" % reason)
            self.stop_active()
            return False
        self.note("release %s is running" % release_id)
        return True

    # ---------------------------------------------------------------- state machine
    def boot_start(self):
        self.activity = "booting"
        self.write_status()
        if self.state.get("phase") == "trial":
            self.warn("interrupted trial: reverting to last_good=%s" % self.state.get("last_good"))
            self.state["phase"] = "rollback"
            self.state["candidate"] = None
            self.state["trial_started"] = None
            self.save_state()
        old_last_good = self.state.get("last_good")
        candidates = []
        for rid in (old_last_good, self.state.get("previous")):
            if rid and rid not in candidates:
                candidates.append(rid)
        for rid in candidates:
            if rid != old_last_good and rid in self.state.get("bad", []):
                continue
            if self.start_release(rid):
                if rid != old_last_good:
                    if old_last_good:
                        self.state["bad"] = sorted(set(self.state.get("bad", []) + [old_last_good]))
                    self.state["previous"] = old_last_good
                self.state["last_good"] = rid
                self.state["active"] = rid
                self.state["phase"] = "stable"
                self.state["candidate"] = None
                self.state["trial_started"] = None
                self.save_state()
                self.fail_count = 0
                # Record one probe result for the status page without making
                # boot fallback depend on upstream connectivity.
                (self.check_health(rid))
                self.next_probe = time.monotonic() + self.config["stable_probe_interval"]
                self.write_status()
                return True
            self.stop_active()
        self.state["phase"] = "degraded"
        self.state["active"] = None
        self.save_state()
        self.write_status()
        return False

    def _candidate_ok(self, release_id):
        if release_id == self.state.get("active"):
            return "candidate is the active release"
        if release_id in self.state.get("bad", []):
            return "candidate is marked bad"
        try:
            rel = self.release(release_id)
        except (ValueError, OSError) as exc:
            return "invalid release: %s" % exc
        errors = rel.validate()
        if errors:
            return "; ".join(errors[:3])
        return None

    def start_trial(self, release_id):
        if self.state.get("phase") != "stable" or self.state.get("active") != self.state.get("last_good"):
            self.last_request_result = "rejected: manager is not stable"
            self.save_state()
            return False
        reason = self._candidate_ok(release_id)
        if reason:
            self.last_request_result = "rejected: %s" % reason
            self.save_state()
            return False
        # A must be healthy before it is stopped; otherwise it cannot be a
        # reliable rollback target.
        healthy, why = self.check_health(self.state["active"])
        if not healthy:
            self.last_request_result = "rejected: active release unhealthy: %s" % why
            self.save_state()
            return False
        try:
            rel = self.release(release_id)
            errors = rel.validate(preflight=True, config=self.config)
        except (ValueError, OSError) as exc:
            self.last_request_result = "rejected: %s" % exc
            self.save_state()
            return False
        if errors:
            self.last_request_result = "rejected: preflight failed: %s" % "; ".join(errors[:3])
            self.save_state()
            return False

        self.state["phase"] = "trial"
        self.state["candidate"] = release_id
        self.state["trial_started"] = now_iso()
        self.state["generation"] = int(self.state.get("generation", 0)) + 1
        self.save_state()
        self.warn("starting trial of %s (last_good=%s)" %
                  (release_id, self.state.get("last_good")))
        self.activity = "trial: stopping %s" % self.state.get("active")
        self.write_status()
        self.stop_active()
        if not self.start_release(release_id):
            self.warn("trial %s failed to start" % release_id)
            self.failover(release_id, self.state.get("last_good"), "trial start failed")
            return False
        self.state["active"] = release_id
        self.save_state()
        self.trial_deadline = time.monotonic() + self.config["trial_seconds"]
        self.trial_fail_count = 0
        self.next_probe = time.monotonic() + self.config["trial_probe_interval"]
        self.write_status(activity="trial: running %s" % release_id)
        return True

    def commit_trial(self):
        candidate = self.state.get("candidate")
        if not candidate:
            return
        old = self.state.get("last_good")
        self.state["previous"] = old
        self.state["last_good"] = candidate
        self.state["active"] = candidate
        self.state["candidate"] = None
        self.state["phase"] = "stable"
        self.state["trial_started"] = None
        self.state["generation"] = int(self.state.get("generation", 0)) + 1
        self.trial_deadline = None
        self.fail_count = 0
        self.next_probe = time.monotonic() + self.config["stable_probe_interval"]
        self.save_state()
        self.warn("committed %s; fallback remains %s" % (candidate, old))
        self.write_status(activity="stable: %s" % candidate)

    def failover(self, failed, fallback, reason, mark_failed=True):
        """Stop the failed release and start fallback.

        This is used for a failed trial and for a stable-release failure.  The
        committed last_good is only advanced after fallback has been started.
        """
        self.warn("failover failed=%s fallback=%s reason=%s" % (failed, fallback, reason))
        self.state["phase"] = "rollback"
        self.state["active"] = None
        if fallback:
            self.state["last_good"] = fallback
            self.state["previous"] = failed
        self.save_state()
        self.activity = "rollback: stopping %s" % failed
        self.write_status()
        self.stop_active()
        if not fallback or not self.start_release(fallback):
            self.state["phase"] = "degraded"
            self.state["active"] = None
            self.save_state()
            self.write_status()
            return False
        # fallback is link-up.  Check the gateway as well; a gateway failure
        # here is treated as an environment problem, not proof against the
        # failed release.
        probe_ok = self.check_health(fallback)[0]
        self.state["active"] = fallback
        self.state["phase"] = "stable"
        self.state["candidate"] = None
        self.state["trial_started"] = None
        if mark_failed and probe_ok and failed:
            self.state["bad"] = sorted(set(self.state.get("bad", []) + [failed]))
        self.state["generation"] = int(self.state.get("generation", 0)) + 1
        self.trial_deadline = None
        self.fail_count = 0
        self.next_probe = time.monotonic() + self.config["stable_probe_interval"]
        self.save_state()
        self.warn("fallback %s is active (probe_ok=%s)" % (fallback, probe_ok))
        self.write_status(activity="stable: %s" % fallback)
        return True

    def manual_rollback(self):
        active = self.state.get("active")
        fallback = self.state.get("previous")
        if active != self.state.get("last_good") or not fallback:
            self.last_request_result = "rejected: no rollback target"
            self.save_state()
            return
        self.last_request_result = "manual rollback %s -> %s" % (active, fallback)
        self.failover(active, fallback, "manual rollback")

    def reset_bad(self, release_id):
        self.state["bad"] = [rid for rid in self.state.get("bad", []) if rid != release_id]
        self.last_request_result = "reset bad %s" % release_id
        self.save_state()

    # ---------------------------------------------------------------- monitors
    def monitor_trial(self):
        exit_info = self._component_exit()
        if exit_info is not None:
            self.failover(self.state.get("candidate"), self.state.get("last_good"),
                          "component %s exited rc=%s" % exit_info)
            return
        now = time.monotonic()
        if now >= self.next_probe:
            ok, reason = self.check_health(self.state.get("active"))
            if ok:
                self.trial_fail_count = 0
            else:
                self.trial_fail_count += 1
                self.warn("trial health failure %d/%d: %s" %
                          (self.trial_fail_count, self.config["trial_fail_limit"], reason))
                if self.trial_fail_count >= self.config["trial_fail_limit"]:
                    self.failover(self.state.get("candidate"), self.state.get("last_good"),
                                  "trial health: %s" % reason)
                    return
            self.next_probe = now + self.config["trial_probe_interval"]
        if self.trial_deadline is not None and now >= self.trial_deadline:
            self.commit_trial()
        self.write_status(activity="trial: running %s" % self.state.get("candidate"))

    def monitor_stable(self):
        exit_info = self._component_exit()
        if exit_info is not None:
            self._handle_stable_failure("component %s exited rc=%s" % exit_info)
            return
        now = time.monotonic()
        if now < self.next_probe:
            self.write_status(activity="stable: %s" % self.state.get("active"))
            return
        ok, reason = self.check_health(self.state.get("active"))
        if ok:
            self.fail_count = 0
        else:
            self.fail_count += 1
            self.warn("stable health failure %d/%d: %s" %
                      (self.fail_count, self.config["stable_fail_limit"], reason))
            if self.fail_count >= self.config["stable_fail_limit"]:
                self._handle_stable_failure("stable health: %s" % reason)
                return
        self.next_probe = now + self.config["stable_probe_interval"]
        self.write_status(activity="stable: %s" % self.state.get("active"))

    def _handle_stable_failure(self, reason):
        active = self.state.get("active")
        fallback = self.state.get("previous")
        self.warn("stable failure active=%s reason=%s" % (active, reason))
        if active and active == self.state.get("last_good") and fallback and \
                fallback != active and fallback not in self.state.get("bad", []):
            self.failover(active, fallback, reason)
            return
        # No usable fallback: restart the current release in place.  This is
        # the old station watchdog's recovery policy, without the A/B switch.
        self.stop_active()
        if self.start_release(active):
            self.state["active"] = active
            self.state["phase"] = "stable"
            self.fail_count = 0
            self.save_state()
            self.next_probe = time.monotonic() + self.config["stable_probe_interval"]
            self.write_status()
        else:
            self.state["phase"] = "degraded"
            self.state["active"] = None
            self.save_state()
            self.write_status()

    def recover_degraded(self):
        now = time.monotonic()
        if now < self.next_probe:
            return
        self.next_probe = now + self.config["restart_backoff"]
        rid = self.state.get("last_good")
        if rid and self.start_release(rid):
            self.state["active"] = rid
            self.state["phase"] = "stable"
            self.state["candidate"] = None
            self.state["trial_started"] = None
            self.fail_count = 0
            self.next_probe = time.monotonic() + self.config["stable_probe_interval"]
            self.save_state()
            self.warn("recovered release %s" % rid)
            self.write_status()
        else:
            self.stop_active()
            self.write_status(activity="degraded")

    # ---------------------------------------------------------------- requests
    def _read_request(self):
        if self.pending_request is None:
            data = read_json(self.request_path)
            if not isinstance(data, dict):
                if self.request_path.exists():
                    self.warn("ignoring invalid request file")
                    try:
                        self.request_path.unlink()
                    except OSError:
                        pass
                return
            try:
                self.request_path.unlink()
            except FileNotFoundError:
                pass
            self.pending_request = data
        req = self.pending_request
        if not isinstance(req, dict):
            self.pending_request = None
            return
        not_before = req.get("not_before")
        if not_before and time.time() < float(not_before):
            self.write_status()
            return
        self.pending_request = None
        self.handle_request(req)

    def handle_request(self, req):
        cmd = req.get("cmd")
        if cmd == "trial":
            release_id = req.get("release")
            if not release_id:
                self.last_request_result = "rejected: missing release"
                self.save_state()
                return
            if self.state.get("phase") != "stable":
                self.last_request_result = "rejected: phase=%s" % self.state.get("phase")
                self.save_state()
                return
            self.last_request_result = "trial requested: %s" % release_id
            self.save_state()
            self.start_trial(release_id)
            if self.state.get("phase") == "trial":
                self.last_request_result = "trial started: %s" % release_id
            elif self.state.get("phase") == "stable":
                self.last_request_result = "trial failed; active=%s" % self.state.get("active")
            else:
                self.last_request_result = "trial failed; phase=%s" % self.state.get("phase")
            self.save_state()
        elif cmd == "rollback":
            self.last_request_result = "rollback requested"
            self.save_state()
            self.manual_rollback()
        elif cmd == "reset_bad":
            self.reset_bad(str(req.get("release", "")))
        else:
            self.last_request_result = "rejected: unknown command %r" % cmd
            self.save_state()

    # ---------------------------------------------------------------- lifecycle
    def acquire_lock(self):
        lock_path = self.run_dir / "manager.lock"
        self.lock_fd = open(lock_path, "w")
        try:
            fcntl.flock(self.lock_fd.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            raise SystemExit("another wifi-ab manager holds %s" % lock_path)
        os.chmod(lock_path, 0o600)

    def install_signals(self):
        def handler(signum, frame):
            # Keep the handler async-signal-safe; the main loop logs the stop.
            self.stop_requested = True
        signal.signal(signal.SIGTERM, handler)
        signal.signal(signal.SIGINT, handler)
        signal.signal(signal.SIGHUP, signal.SIG_IGN)

    def _discard_stale_requests(self):
        if self.request_path.exists():
            stale = self.run_dir / ("request.stale-" + time.strftime("%Y%m%d-%H%M%S"))
            try:
                os.replace(self.request_path, stale)
                self.warn("ignored stale request file %s" % stale)
            except OSError:
                pass

    def shutdown(self):
        self.activity = "shutting down"
        self.write_status()
        self.stop_active()
        self.save_state()

    def run(self):
        self.install_signals()
        try:
            resource.setrlimit(resource.RLIMIT_CORE, (resource.RLIM_INFINITY, resource.RLIM_INFINITY))
        except (ValueError, OSError):
            pass
        self.acquire_lock()
        if self._old_service_running():
            raise SystemExit("the old wifi_station service is still running")
        self._kill_stale_children()
        self._discard_stale_requests()
        # A manager restart always starts from the committed release.  A trial
        # that was not committed before the crash is deliberately discarded.
        self.boot_start()
        while not self.stop_requested:
            self._read_request()
            phase = self.state.get("phase")
            if phase == "trial":
                self.monitor_trial()
            elif phase == "stable":
                self.monitor_stable()
            elif phase == "degraded":
                self.recover_degraded()
            else:
                self.write_status()
            self.write_status()
            time.sleep(0.25)
        self.shutdown()


def setup_cleanup(manager):
    """Kill only processes recorded as belonging to a stopped manager."""
    if manager._old_service_running():
        raise SystemExit("the old wifi_station service is running")
    manager._kill_stale_children()
    manager._clean_runtime()


def main():
    parser = argparse.ArgumentParser(description="A/B manager for the userspace Wi-Fi station")
    parser.add_argument("--root", default="/root/userspace_wifi")
    parser.add_argument("--state-dir", default="/var/db/wifi_ab")
    parser.add_argument("--run-dir", default="/var/run/wifi_ab")
    parser.add_argument("--check-release", metavar="ID")
    parser.add_argument("--preflight", action="store_true")
    parser.add_argument("--cleanup", action="store_true")
    parser.add_argument("--version", action="store_true")
    args = parser.parse_args()
    if args.version:
        print(VERSION)
        return 0
    if args.check_release:
        config = dict(DEFAULT_CONFIG)
        config["_coredumps"] = Path(args.root) / "coredumps"
        try:
            rel = Release(args.root, args.check_release, config)
            errors = rel.validate(preflight=args.preflight, config=config)
        except (ValueError, OSError) as exc:
            print("FAIL: %s" % exc)
            return 1
        if errors:
            for error in errors:
                print("FAIL: %s" % error)
            return 1
        print("OK: %s" % args.check_release)
        return 0
    manager = Manager(args)
    if args.cleanup:
        setup_cleanup(manager)
        return 0
    manager.run()
    return 0


if __name__ == "__main__":
    sys.exit(main())
