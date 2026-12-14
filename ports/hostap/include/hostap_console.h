/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    hostap_console.h
 * @brief   The console binding for the imported hostap world.
 *
 * hostap's logging calls printf()/vprintf() directly (src/utils/wpa_debug.c);
 * with the libc names unbound in this freestanding image those calls would
 * reach newlib's FILE-based printf, which is not part of the image.  The hostap
 * compile world force-includes hostap_printf_bind.h, which maps printf to
 * printf_ and vprintf to vprintf_.  This file owns those two functions: format
 * one bounded line, then hand it to the registered sink.
 *
 * The sink is registered by the case (its own locked console writer) so the
 * hostap task and the case task serialize on the same lock.  Before a case
 * registers, the sink is the BSP's uart_early_puts; that keeps early hostap
 * init output visible and never blocks on a lock that does not exist yet.
 */
#ifndef HOSTAP_CONSOLE_H
#define HOSTAP_CONSOLE_H

/* Register the line sink (NULL restores the default UART sink).  The sink is
 * called with one NUL-terminated line, without the trailing newline, and must
 * not recurse into printf_(). */
void lkpi_hostap_console_set_sink(void (*sink)(const char *line));

/* The functions hostap_printf_bind.h maps the libc names onto.  They return
 * the number of bytes the formatted line would have taken, like printf. */
int printf_(const char *format, ...);
int vprintf_(const char *format, __builtin_va_list va);

#endif /* HOSTAP_CONSOLE_H */
