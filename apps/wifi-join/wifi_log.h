/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    wifi_log.h
 * @brief   The image's one console writer: boot-relative timestamp, level
 *          threshold, whole-line assembly and no blank lines.
 *
 * Every application line, every LinuxKPI log line, the hostap printf binding
 * and the BSP USB console feed this sink.  A line is assembled until '\n';
 * an empty string never reaches the UART, and the trailing CR/LF the caller
 * may have brought is reduced to exactly one LF (the polled UART expands LF
 * to CRLF).
 *
 * Levels follow uLog's ascending order.  ALWAYS is above CRITICAL and is
 * never filtered, so judged anchors and one-shot diagnostic records survive
 * any threshold.  The default threshold is INFO.
 */
#ifndef WIFI_LOG_H
#define WIFI_LOG_H

#include <stdarg.h>

#include "ulog.h"

#ifndef WIFI_LOG_DEFAULT_LEVEL
#define WIFI_LOG_DEFAULT_LEVEL	ULOG_INFO_LEVEL
#endif

/* Create the console lock and register the KPI, hostap and BSP USB sinks.
 * Call once from main() after osKernelInitialize() and before the first task
 * exists.  Idempotent. */
void wifi_log_init(void);

/* Runtime threshold (the default is WIFI_LOG_DEFAULT_LEVEL). */
void wifi_log_set_level(ulog_level_t level);
ulog_level_t wifi_log_get_level(void);
int wifi_log_level_enabled(ulog_level_t level);

/* One complete formatted line, level-filtered.  The caller does not supply a
 * newline: the sink owns line termination. */
void wifi_log_emit(ulog_level_t level, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

/* The legacy BSP glue symbol and the BSP's per-level entry both resolve here
 * in a wifi-stack image.  usb_console_line is INFO and keeps its varargs
 * shape because the imported log headers call it directly. */
void usb_console_line(const char *fmt, ...)
    __attribute__((format(printf, 1, 2)));

/* Iperf-style one-line result: [ID] 0.000-<seconds> sec, transfer in MBytes
 * and bandwidth in Mbits/sec.  The machine-readable `bytes=... ms=...
 * kbit=... type=...` anchor stays separate and is emitted at ALWAYS. */
void wifi_log_iperf(const char *tag, const char *label, const char *name,
    unsigned long bytes, unsigned ms, int type);

/* The driver's "failed to get tx report from firmware" lines counted where
 * the KPI sink sees them. */
unsigned long wifi_sta_tx_report_purges(void);

#define WLOG_AT(level, ...)						\
	do {								\
		if (wifi_log_level_enabled(level))			\
			wifi_log_emit((level), __VA_ARGS__);		\
	} while (0)

#define WLOG_VERBOSE(...)	WLOG_AT(ULOG_VERBOSE_LEVEL, __VA_ARGS__)
#define WLOG_DEBUG(...)		WLOG_AT(ULOG_DEBUG_LEVEL, __VA_ARGS__)
#define WLOG_INFO(...)		WLOG_AT(ULOG_INFO_LEVEL, __VA_ARGS__)
#define WLOG_WARN(...)		WLOG_AT(ULOG_WARNING_LEVEL, __VA_ARGS__)
#define WLOG_ERROR(...)		WLOG_AT(ULOG_ERROR_LEVEL, __VA_ARGS__)
#define WLOG_CRITICAL(...)	WLOG_AT(ULOG_CRITICAL_LEVEL, __VA_ARGS__)
#define WLOG_ALWAYS(...)	WLOG_AT(ULOG_ALWAYS_LEVEL, __VA_ARGS__)

#endif /* WIFI_LOG_H */
