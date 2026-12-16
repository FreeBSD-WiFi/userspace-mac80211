# Console logging

All console lines of a wifi-stack image after the kernel/logger are produced
through `apps/wifi-join/wifi_log.c`.  The format follows the reference
console discipline (boot-relative timestamp, one line, one level, one sink)
and the iperf2 text summary shape for throughput reports.

## Line shape

```
[   0.000] wifi-tput: boot
[   0.034] lkpi-usb: probe rc=0
[  30.149] wifi-tput: phase 1 report bytes=157679640 ms=30148 kbit=41840 type=0
[  30.149] wifi-tput: iperf [1] 0.000-30.148 sec 150.38 MBytes 41.84 Mbits/sec name=tcpdn type=0
```

- One boxed millisecond stamp per printed line: `[%4u.%03u] ` from the
  generic counter, lazily zeroed at the first printed line.
- Every line is assembled until `\n`; `\r` is dropped and the UART owns the
  LF -> CRLF expansion.  An empty line is dropped, so callers never emit
  blank lines.  A line longer than the 1024-byte cap is split into stamped
  continuations, never truncated.
- The sink is the only writer.  Application lines and the KPI/BSP-USB paths
  format under the same lock as the UART write; the KPI guard acquires it
  without blocking for interrupt/critical-section callers (those lines are
  dropped, as before).  The hostap binding formats in its own task with the
  per-task newlib reent, then its line write takes the lock.
- `WLOG_*` macros skip argument formatting when the level is filtered.

## Levels

`ulog_level_t` (in `ports/freertos/ulog.h`) is ascending, including
`ULOG_ALWAYS_LEVEL`, which is never filtered:

| Level | Use |
|---|---|
| `VERBOSE` | per-URB / per-event trace (`usb: urb#`, `free_urb`) |
| `DEBUG` | inner-loop/state detail (`ba start tid=...`, zcd per-message, KPI diagnostics) |
| `INFO` | lifecycle and one-shot diagnostics (chip/firmware/netif, monitors, counters) |
| `WARNING` | recoverable anomaly (RX overrun clamp, compiler-side warnings) |
| `ERROR` | failure paths |
| `CRITICAL` | fatal |
| `ALWAYS` | judged anchors, PASS/FAIL lines and the bounded records a bench round reads; never filtered |

The default threshold is `ULOG_INFO_LEVEL`; `wifi_log_set_level()` changes it
at runtime.  Evidence lines are emitted at `ALWAYS` so raising the threshold
never silences a verdict or a judge anchor.

## Iperf-style results

`wifi_log_iperf(tag, label, name, bytes, ms, type)` prints one INFO line in the
iperf2 text-summary shape:

```
<tag>: iperf [<label>] 0.000-<sec>.<ms> sec <MBytes> MBytes <Mbits> Mbits/sec name=<name> type=<t>
```

The machine anchor (`phase N report bytes=... ms=... kbit=... type=...`,
`wifi-join: tcp type=...`, `wifi-ap: tput ... done ...`) remains at `ALWAYS`;
the iperf line is a human-readable companion derived from the same
`bytes`/`ms` values.  `bytes/1024^2` (binary `MBytes`, as iperf2 reports)
and `bytes*8/(ms*1000)` Mbit/s are integer arithmetic (the image is compiled
with `-mgeneral-regs-only`; no floating point).

## Inventory (print sites changed or routed)

(Call-site counts are the `WLOG_*` occurrences in the tree after the change;
the raw fault witnesses listed below are intentionally unchanged.)

| Source | Sites | Policy |
|---|---:|---|
| `apps/wifi-join/wifi_log.[ch]` | new | timestamp, level gate, line assembler, KPI/hostap/BSP sinks, iperf helper |
| `apps/wifi-join/main.c` | 19 | boot/join/tcp PASS/FAIL anchors `ALWAYS`; E8/counters `INFO`; iperf summary added after `tcp` |
| `apps/wifi-join/wifi_radio.c` | 11 | probe/lifecycle `INFO`, FAIL anchors `ALWAYS`; old console/lock/KPI sink removed |
| `apps/wifi-join/wifi_sta.c` | 21 | PASS/FAIL, join/netif/ping anchors `ALWAYS`; state/eapol/key `INFO`; per-TID BA `DEBUG` |
| `apps/wifi-join/wifi_zerocd.c` | 23 | switch/fail anchors `ALWAYS`, ZLP/interface state `INFO`, per-message CSW `DEBUG` |
| `apps/wifi-ap/main.c` | 43 | every judge/harness anchor and PASS/FAIL/parked `ALWAYS`; links/wait/diag details `INFO`; iperf summaries for up/down |
| `apps/wifi-8189/ap_8189.c` | 30 | boot/A1-A3 anchors, fail/parked, and read-only `apdiag` lines `ALWAYS` |
| `apps/wifi-8189/ap_tput_8189.c` | 16 | join/cpu record, phase begin/report/census/stall/done and END `ALWAYS` |
| `apps/wifi-tput/main.c` | 71 | phase begin/report/done, stalls, censuses, txhealth, skbq rows, lat, ping anchors `ALWAYS`; snap/monitor/watch/witness/counters `INFO`; iperf summary after each report |
| `apps/wifi-tput/freeze_probe.c` | 9 | FREEZE/PROBE FAIL/WIT FAIL `ALWAYS`; WIT alive and PROBE armed `INFO` |
| `apps/wifi-tput/seam_probe.c` | 9 | all one-shot seam/watch records `INFO` |
| `apps/wifi-tput/skb_geo_probe.c` | 4 | all GEO records `INFO` |
| `apps/wifi-tput/skb_hold.c` | 11 | HOLD/WATCH/census-hold/monitor records `INFO` |
| `apps/wifi-tput/stab_probe.c` | 1 | STAB record `INFO` |
| `apps/wifi-scan/main.c`, `apps/wifi-fullscan/main.c`, `apps/wifi-probe/main.c` | 11 each | PASS/FAIL, scan rows and probe evidence `ALWAYS`; step counters/ready `INFO` |
| `ports/freertos/ulog.h` | - | VERBOSE/DEBUG/INFO/WARNING/ERROR/CRITICAL/ALWAYS vocabulary; `ALWAYS` distinct and highest |
| `linuxkpi/**` and `ports/{libusb,usb-cherryusb}` | 93 `lkpi_printf` sites | existing levels routed through the sink; DEBUG/VERBOSE filtered by default; temporary `BC:` debug lines downgraded to DEBUG; `free_urb`/`urb#` trace to VERBOSE |
| `ports/hostap/**` + vendored wpa_supplicant | 27 port `printf` sites + `printf_` binding | hostap lines enter the same sink at `INFO`; wpa's own level gate runs before `printf_` (debug level 3 = INFO in the images) |
| `cherryusb_rk3568/platform/board/rk3568-itx/usb/{log.h,usb_glue.c}` | 11 `LOG_*` macros + `usbh_printf` | BSP `LOG_*` now carries a level through `usb_log_write`/`usbh_console_sink_register`; the stack formats under its lock; standalone BSP images keep the old `usb_console_line` fallback; `usbh_console_printf` screens [E/W/D] prefixes |
| bench parsers `tests/bench/wifi_tput_judge.py`, `wifi_tput.sh` | 3 anchored checks | accept the optional `[sec.mmm]` prefix; unanchored regexes already tolerate it |

### Deliberately raw (not timestamped)

The following paths run before the logger exists or from a fault/restricted
context and must not take locks or format through newlib:

- early boot breadcrumbs (`boot: ...`, `image: fingerprint`, `gicv3: ...`,
  `tick: ...`) printed by the BSP startup/platform code;
- fatal/assert/emergency prints in the BSP (`fatal:`, `assert:`) and the
  `board_fatal_witness()` dumps (`wifi-tput: fw slots`, `fw ev`, `fw mem`,
  `fwc slots`, `fwc ev`, `fwc mem`) emitted from the fault handler with raw
  `uart_early_*` calls;
- the run-time freeze counter ISR does not print from the interrupt.

Everything the application, LinuxKPI, hostap and the USB glue print after
`wifi_log_init()` is stamped and level-gated.

## Compatibility with the bench

Judged lines are inside the text, not at column 0; the bench regexes search
within the line.  The anchored join-case FAIL/PASS checks were updated to
allow the optional stamp.  Existing `runs/` evidence stays historical and
untouched.
