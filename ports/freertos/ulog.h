/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Minimal uLog vocabulary required by the external LinuxKPI compatibility
 * layer. The upstream baseline linked the MIT uLog implementation; the KPI
 * only names the severity levels, and this image's console sink owns the
 * formatting. Values follow uLog's ascending severity order.
 */
#ifndef ULOG_H
#define ULOG_H

typedef enum {
	ULOG_DEBUG_LEVEL = 0,
	ULOG_INFO_LEVEL,
	ULOG_WARNING_LEVEL,
	ULOG_ERROR_LEVEL,
	ULOG_CRITICAL_LEVEL,
	/* the KPI queue-owner audit's "print even at quiet levels" name; the
	 * external face uses it for the bounded diagnostics a bench round asks
	 * for, so it maps to the highest severity this sink always prints */
	ULOG_ALWAYS_LEVEL = ULOG_CRITICAL_LEVEL
} ulog_level_t;

#endif /* ULOG_H */
