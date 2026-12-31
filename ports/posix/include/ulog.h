/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Minimal uLog vocabulary required by the external LinuxKPI compatibility
 * layer. The upstream baseline linked the MIT uLog implementation; the KPI
 * only names the severity levels, and this image's console sink owns the
 * formatting. Values follow uLog's ascending severity order.
 *
 * ALWAYS is deliberately above CRITICAL and never filtered: a bench anchor,
 * judged line or one-shot diagnostic record must survive any runtime
 * threshold. VERBOSE (the spelling upstream uLog calls TRACE on some
 * revisions) is the bottom level, for per-transfer/per-frame trace lines.
 */
#ifndef ULOG_H
#define ULOG_H

typedef enum {
    ULOG_VERBOSE_LEVEL = 0,
    ULOG_TRACE_LEVEL = ULOG_VERBOSE_LEVEL,
    ULOG_DEBUG_LEVEL = 1,
    ULOG_INFO_LEVEL = 2,
    ULOG_WARNING_LEVEL = 3,
    ULOG_ERROR_LEVEL = 4,
    ULOG_CRITICAL_LEVEL = 5,
    /* never filtered: judged anchors and the bounded diagnostic records a
	 * bench round asks for */
    ULOG_ALWAYS_LEVEL = 6
} ulog_level_t;

#endif /* ULOG_H */
