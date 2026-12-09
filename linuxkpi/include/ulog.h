/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Minimal uLog vocabulary required by linuxkpi_impl.h / linuxkpi_core.c.
 * The upstream baseline linked the MIT uLog implementation; linuxkpi only
 * names the severity levels here, and the image's console sink owns the
 * formatting. Values follow uLog's ascending severity order.
 */
#ifndef ULOG_H
#define ULOG_H

typedef enum {
	ULOG_DEBUG_LEVEL = 0,
	ULOG_INFO_LEVEL,
	ULOG_WARNING_LEVEL,
	ULOG_ERROR_LEVEL,
	ULOG_CRITICAL_LEVEL
} ulog_level_t;

#endif /* ULOG_H */
