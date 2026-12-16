/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    wifi_log.c
 * @brief   One locked, timestamped, levelled line sink for the whole image.
 *
 * Ownership:
 *   - application code calls the WLOG_* macros (wifi_log_emit);
 *   - LinuxKPI lkpi_printf()/dev_printk() formats under the same lock and
 *     hands the resulting chunk to the KPI sink;
 *   - hostap's printf_ binding hands a complete line to the hostap sink;
 *   - the BSP USB stack hands (level, fmt, va_list) through
 *     usbh_console_sink_register(), so the BSP does not format or write the
 *     line itself and a multi-call USB_LOG_* header/body pair joins as one
 *     line;
 *   - BSP first-party LOG_* calls arrive through usb_log_write() on the same
 *     path.
 *
 * The sink assembles a line until '\n'.  '\r' is dropped, an empty line is
 * dropped, and a line that reaches the buffer cap is flushed (split) rather
 * than dropped.  The timestamp is emitted once per flushed line:
 * "[%4u.%03u] " from the generic counter, lazily zeroed at the first printed
 * line (the same shape as the reference console).  A dropped DEBUG/VERBOSE
 * line does not advance the zero point.
 *
 * Locking: the mutex is only taken in task context.  Pre-scheduler calls are
 * single-threaded and write unlocked.  IRQ/critical-section callers are
 * dropped: the KPI guard is a non-blocking try-lock, the BSP USB path also
 * uses the try-lock, and the application path refuses an IRQ-masked context
 * before touching newlib's formatting state.
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "os/cmsis2/cmsis2.h"
#include "uart.h"
#include "generic_timer.h"
#include "usb_glue.h"
#include "wifi_log.h"

#if defined(CONFIG_HOSTAP_AP) || defined(CONFIG_WPA_STA)
#include "hostap_console.h"
#define WIFI_LOG_HAS_HOSTAP	1
#else
#define WIFI_LOG_HAS_HOSTAP	0
#endif

extern volatile uint32_t os_crit_nest;
extern void lkpi_log_sink_register(void (*sink)(ulog_level_t level,
    const char *line));
extern void lkpi_log_guard_register(int (*trylock)(void), void (*unlock)(void));

#define WIFI_LOG_LINE_MAX	1024u
#define WIFI_LOG_FMT_MAX		1024u

static osMutexId_t g_log_mtx;
static volatile ulog_level_t g_log_level = WIFI_LOG_DEFAULT_LEVEL;
static char g_line[WIFI_LOG_LINE_MAX];
static unsigned int g_line_len;
static ulog_level_t g_line_level = ULOG_VERBOSE_LEVEL;
static uint64_t g_stamp_t0;
static int g_log_ready;
static unsigned long g_tx_report_purges;

static int
log_lock(void)
{
	uint64_t daif;

	if (osThreadGetId() == NULL)
		return 0;	/* pre-scheduler: one caller, nothing to protect */
	if (g_log_mtx == NULL)
		return -1;
	if (os_crit_nest != 0u)
		return -1;
	__asm__ __volatile__("mrs %0, daif" : "=r"(daif));
	if ((daif & (1ull << 7)) != 0ull)
		return -1;
	return osMutexAcquire(g_log_mtx, osWaitForever) == osOK ? 1 : -1;
}

static int
log_trylock(void)
{
	uint64_t daif;

	if (g_log_mtx == NULL)
		return 0;
	if (os_crit_nest != 0u)
		return 0;
	__asm__ __volatile__("mrs %0, daif" : "=r"(daif));
	if ((daif & (1ull << 7)) != 0ull)
		return 0;
	return osMutexAcquire(g_log_mtx, 0u) == osOK;
}

static void
log_unlock(void)
{
	if (g_log_mtx != NULL)
		(void)osMutexRelease(g_log_mtx);
}

static void
stamp_render(char out[16])
{
	uint64_t now, freq, delta, sec;
	unsigned int msec;

	if (g_stamp_t0 == 0u) {
		g_stamp_t0 = gtimer_count_get();
		if (g_stamp_t0 == 0u)
			g_stamp_t0 = 1u;	/* counter really read 0 */
	}
	now = gtimer_count_get();
	delta = now > g_stamp_t0 ? now - g_stamp_t0 : 0u;
	freq = gtimer_freq_get();
	if (freq == 0u)
		freq = 1u;
	sec = delta / freq;
	msec = (unsigned int)(((delta % freq) * 1000ull) / freq);
	(void)snprintf(out, 16u, "[%4u.%03u] ", (unsigned int)sec, msec);
}

static void
line_flush_locked(void)
{
	char stamp[16];

	if (g_line_len != 0u &&
	    (int)g_line_level >= (int)g_log_level) {
		g_line[g_line_len] = '\0';
		stamp_render(stamp);
		uart_early_puts(stamp);
		uart_early_puts(g_line);
		uart_early_putc('\n');
	}
	g_line_len = 0u;
	g_line_level = ULOG_VERBOSE_LEVEL;
}

static void
line_feed_locked(ulog_level_t level, const char *text, size_t len)
{
	size_t i;

	for (i = 0u; i < len; i++) {
		char c = text[i];

		if (c == '\r')
			continue;
		if (c == '\n') {
			line_flush_locked();
			continue;
		}
		if (g_line_len == WIFI_LOG_LINE_MAX - 1u)
			line_flush_locked();
		g_line[g_line_len++] = c;
		if ((int)level > (int)g_line_level)
			g_line_level = level;
	}
}

static ulog_level_t
bsp_level_to_ulog(int level)
{
	switch (level) {
	case USBH_LOG_VERBOSE:
		return ULOG_VERBOSE_LEVEL;
	case USBH_LOG_DEBUG:
		return ULOG_DEBUG_LEVEL;
	case USBH_LOG_WARNING:
		return ULOG_WARNING_LEVEL;
	case USBH_LOG_ERROR:
		return ULOG_ERROR_LEVEL;
	case USBH_LOG_CRITICAL:
		return ULOG_CRITICAL_LEVEL;
	case USBH_LOG_ALWAYS:
		return ULOG_ALWAYS_LEVEL;
	case USBH_LOG_INFO:
	default:
		return ULOG_INFO_LEVEL;
	}
}

/* The KPI guard has already acquired the lock before lkpi_vlog calls here;
 * this function must not take it again. */
static void
kpi_sink(ulog_level_t level, const char *line)
{
	if (line == NULL)
		return;
	if (strstr(line, "failed to get tx report from firmware") != NULL)
		g_tx_report_purges++;
	line_feed_locked(level, line, strlen(line));
}

/* The BSP's USB sink: format under the lock, then feed the assembler.  It is
 * reached from the hub/class threads and from the xHCI error/interrupt paths,
 * so a busy lock or an IRQ-masked context drops the diagnostic rather than
 * blocking. */
static void
usbh_sink(int bsp_level, const char *fmt, va_list ap)
{
	char text[WIFI_LOG_FMT_MAX];
	int n;
	int locked;
	ulog_level_t level = bsp_level_to_ulog(bsp_level);

	if (fmt == NULL)
		return;
	locked = log_lock();
	if (locked < 0)
		return;
	n = vsnprintf(text, sizeof(text), fmt, ap);
	if (n > 0) {
		size_t len = (size_t)n < sizeof(text) ? (size_t)n :
		    sizeof(text) - 1u;

		/* The imported USB_LOG_* macro emits its [E/...] / [W/...]
		 * prefix as a separate CONFIG_USB_PRINTF fragment.  Carry the
		 * severity into the pending line so the level is not lost. */
		if (len >= 3u && text[0] == '[' && text[2] == '/') {
			if (text[1] == 'E')
				level = ULOG_ERROR_LEVEL;
			else if (text[1] == 'W')
				level = ULOG_WARNING_LEVEL;
			else if (text[1] == 'D')
				level = ULOG_DEBUG_LEVEL;
		}
		line_feed_locked(level, text, len);
	}
	if (locked == 1)
		log_unlock();
}

#if WIFI_LOG_HAS_HOSTAP
static void
hostap_sink(const char *line)
{
	int locked;

	if (line == NULL)
		return;
	locked = log_lock();
	if (locked < 0)
		return;
	line_feed_locked(ULOG_INFO_LEVEL, line, strlen(line));
	line_feed_locked(ULOG_INFO_LEVEL, "\n", 1u);
	if (locked == 1)
		log_unlock();
}
#endif

void
wifi_log_init(void)
{
	const osMutexAttr_t attr = {
		.name = "wifi-log",
		.attr_bits = osMutexPrioInherit,
	};

	if (g_log_ready)
		return;
	if (g_log_mtx == NULL)
		g_log_mtx = osMutexNew(&attr);
	/* Register even when creation failed: the KPI/BSP try-locks then
	 * return 0 and drop diagnostics instead of formatting unlocked. */
	lkpi_log_sink_register(kpi_sink);
	lkpi_log_guard_register(log_trylock, log_unlock);
	usbh_console_sink_register(usbh_sink);
#if WIFI_LOG_HAS_HOSTAP
	lkpi_hostap_console_set_sink(hostap_sink);
#endif
	g_log_ready = 1;
}

void
wifi_log_set_level(ulog_level_t level)
{
	if ((int)level < (int)ULOG_VERBOSE_LEVEL)
		level = ULOG_VERBOSE_LEVEL;
	if ((int)level > (int)ULOG_ALWAYS_LEVEL)
		level = ULOG_ALWAYS_LEVEL;
	g_log_level = level;
}

ulog_level_t
wifi_log_get_level(void)
{
	return g_log_level;
}

int
wifi_log_level_enabled(ulog_level_t level)
{
	return (int)level >= (int)g_log_level;
}

void
wifi_log_emit(ulog_level_t level, const char *fmt, ...)
{
	char text[WIFI_LOG_FMT_MAX];
	va_list ap;
	int n;
	int locked;

	if (fmt == NULL || !wifi_log_level_enabled(level))
		return;
	locked = log_lock();
	if (locked < 0)
		return;
	va_start(ap, fmt);
	n = vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	if (n < 0) {
		if (locked == 1)
			log_unlock();
		return;
	}
	line_feed_locked(level, text,
	    (size_t)n < sizeof(text) ? (size_t)n : sizeof(text) - 1u);
	line_feed_locked(level, "\n", 1u);
	if (locked == 1)
		log_unlock();
}

void
usb_console_line(const char *fmt, ...)
{
	char text[WIFI_LOG_FMT_MAX];
	va_list ap;
	int n;
	int locked;

	if (fmt == NULL || !wifi_log_level_enabled(ULOG_INFO_LEVEL))
		return;
	locked = log_lock();
	if (locked < 0)
		return;
	va_start(ap, fmt);
	n = vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	if (n < 0) {
		if (locked == 1)
			log_unlock();
		return;
	}
	line_feed_locked(ULOG_INFO_LEVEL, text,
	    (size_t)n < sizeof(text) ? (size_t)n : sizeof(text) - 1u);
	line_feed_locked(ULOG_INFO_LEVEL, "\n", 1u);
	if (locked == 1)
		log_unlock();
}

unsigned long
wifi_sta_tx_report_purges(void)
{
	return g_tx_report_purges;
}

void
wifi_log_iperf(const char *tag, const char *label, const char *name,
    unsigned long bytes, unsigned ms, int type)
{
	uint64_t mbytes_x100;
	uint64_t mbits_x100;

	if (tag == NULL || label == NULL || name == NULL)
		return;
	mbytes_x100 = ((uint64_t)bytes * 100u) / (1024ull * 1024ull);
	mbits_x100 = ms != 0u ?
	    ((uint64_t)bytes * 800ull) / ((uint64_t)ms * 1000ull) : 0u;
	WLOG_INFO("%s: iperf [%s] 0.000-%u.%03u sec %lu.%02lu MBytes "
	    "%lu.%02lu Mbits/sec name=%s type=%d", tag, label,
	    ms / 1000u, ms % 1000u,
	    (unsigned long)(mbytes_x100 / 100u),
	    (unsigned long)(mbytes_x100 % 100u),
	    (unsigned long)(mbits_x100 / 100u),
	    (unsigned long)(mbits_x100 % 100u), name, type);
}
