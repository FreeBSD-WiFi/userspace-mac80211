/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    hostap_console.c
 * @brief   printf_/vprintf_ for the imported hostap world (see the header).
 *
 * One bounded line, one sink.  The sink is the case's locked console writer
 * once a case registers it; before that it is the BSP early UART.  Formatting
 * uses newlib's vsnprintf with the per-task reent the BSP already installs
 * (2026-12-12 F10 fix), so two tasks can format at the same time; only the
 * line write needs the case lock.
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "hostap_console.h"

#define LKPI_HOSTAP_LINE_MAX	256u

/* the BSP's unbuffered console writer; declared here so the hostap world does
 * not need the BSP driver headers */
extern void uart_early_puts(const char *s);

static void (*lkpi_hostap_sink)(const char *line);

void
lkpi_hostap_console_set_sink(void (*sink)(const char *line))
{
	lkpi_hostap_sink = sink;
}

static void
lkpi_hostap_write_line(const char *line)
{
	if (lkpi_hostap_sink != NULL) {
		lkpi_hostap_sink(line);
		return;
	}
	uart_early_puts(line);
	uart_early_puts("\r\n");
}

int
vprintf_(const char *format, __builtin_va_list va)
{
	char line[LKPI_HOSTAP_LINE_MAX];
	size_t len;
	int n;

	if (format == NULL)
		return -1;
	n = vsnprintf(line, sizeof(line), format, va);
	if (n < 0)
		return n;
	len = strlen(line);
	while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r'))
		line[--len] = '\0';
	if (len > 0u)
		lkpi_hostap_write_line(line);
	return n;
}

int
printf_(const char *format, ...)
{
	va_list ap;
	int n;

	va_start(ap, format);
	n = vprintf_(format, ap);
	va_end(ap);
	return n;
}
