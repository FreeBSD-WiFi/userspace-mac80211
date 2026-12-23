/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    linuxkpi_core.c
 * @brief   The linuxkpi service bodies: allocation, logging, time and delays, locks,
 *          completion, workqueues, timers and wait queues, on the CMSIS-RTOS2 facade.
 *
 * @design adapter over one OS surface. The contract header declares the Linux services
 *         as `lkpi_*` functions and the Linux names as macros over them; this file is
 *         the single implementation behind that face, and it reaches the OS only through
 *         the CMSIS-RTOS2 facade (os/cmsis2/cmsis2.h), which is what lets one body serve
 *         the board's ThreadX and the host's FreeRTOS build. Two mechanisms deserve
 *         naming: the objects are fixed-size shells cast onto the contract's opaque
 *         storage slots (linuxkpi_impl.h pins the sizes), and the completion carries a
 *         sticky marker for complete_all() so every later waiter passes without the
 *         marker ever being consumed. Reference for the family shapes: the Linux
 *         semantics quoted in the contract header's comments and the FreeBSD linuxkpi
 *         file family (sys/compat/linuxkpi/common/src/linux_work.c, linux_lock.c,
 *         linux_compat.c) this project's port tradition follows.
 * @date    08.10.2026
 */

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__FreeBSD__) && !defined(LKPI_USERSPACE)
#include <sys/kernel.h>
#endif

#include "linuxkpi_core.h"
#include "linuxkpi_impl.h"

/*
 * The join trace is the workqueue's own naming face: which work body holds the
 * worker and which schedule was refused.  It used to be a compile-line lever
 * only; the C6T diagnostic profile selects it through Kconfig so the same
 * source serves both builds.
 */
#if defined(CONFIG_LKPI_WQ_TRACE) && !defined(LKPI_JOIN_TRACE)
#define LKPI_JOIN_TRACE 1
#endif

#ifdef CONFIG_LKPI_CENSUS
#include "lkpi_census.h"
#endif

#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/interrupt.h>

/* ------------------------------------------------------------------ */
/* logging                                                             */
/* ------------------------------------------------------------------ */

static void (*lkpi_sink)(ulog_level_t level, const char *line);

void lkpi_log_sink_register(void (*sink)(ulog_level_t level, const char *line))
{
	lkpi_sink = sink;
}

/*
 * Serialization for the log's formatting step.  The newlib formatter keeps its
 * state in one shared reent block, so formatting a log line while another task
 * formats a console line corrupts it.  The console case (the T2 throughput
 * case's anchors and monitor) takes its own mutex; the log sink cannot take
 * that blocking mutex from inside the engine's critical sections (2026-12-11:
 * the tx-report worker stopped, auth frames never left).  The platform
 * therefore registers a NON-BLOCKING try-lock: a log line formats only when
 * the console lock is immediately available; otherwise the line is dropped.
 * A drop is a diagnostic loss, never a data-path event.  With no guard
 * registered (early boot, host builds) the old unsynchronized behavior stands.
 */
static int (*lkpi_log_trylock)(void);
static void (*lkpi_log_unlock)(void);

void lkpi_log_guard_register(int (*trylock)(void), void (*unlock)(void))
{
	lkpi_log_trylock = trylock;
	lkpi_log_unlock = unlock;
}

static int lkpi_log_guard_take(void)
{
	if (lkpi_log_trylock == NULL)
		return 1;
	return lkpi_log_trylock() ? 1 : 0;
}

static void lkpi_log_guard_give(int taken)
{
	if (taken && lkpi_log_unlock != NULL)
		lkpi_log_unlock();
}

#ifdef CONFIG_LKPI_CENSUS
/*
 * The census this core contributes: the delay primitives' call counts, the
 * amounts they were asked for, and the time they actually spent - with the
 * callers of the ones that can sleep away a whole tick (a sub-millisecond
 * request costs one 1 kHz tick here; a millisecond sleep was granted as asked).
 * The caller tables answer the follow-up question: which code path is sleeping,
 * by return address, mapped back to a symbol offline.
 */
struct lkpi_core_census {
	uint32_t	udelay_calls;
	uint64_t	udelay_req_us;
	struct lkpi_census_sites	udelay_where;
	uint32_t	mdelay_calls;
	uint64_t	mdelay_req_ms;
	uint32_t	usleep_calls;
	uint64_t	usleep_req_us;
	struct lkpi_census_sites	usleep_where;
	uint32_t	msleep_calls;
	uint64_t	msleep_req_ms;
	struct lkpi_census_sites	msleep_where;
	uint32_t	printf_calls;
	uint64_t	printf_bytes;
};

static struct lkpi_core_census lkpi_core_census_state;

void
lkpi_core_census_reset(void)
{

	(void)memset(&lkpi_core_census_state, 0, sizeof(lkpi_core_census_state));
}

void
lkpi_core_census_print(void)
{
	struct lkpi_core_census *c = &lkpi_core_census_state;

	lkpi_printf(ULOG_INFO_LEVEL, "perf census: D udelay n=%u req_us=%llu\n",
	    c->udelay_calls, c->udelay_req_us);
	lkpi_census_sites_print("perf census: D udelay_spent", &c->udelay_where);
	lkpi_printf(ULOG_INFO_LEVEL, "perf census: D usleep n=%u req_us=%llu\n",
	    c->usleep_calls, c->usleep_req_us);
	lkpi_census_sites_print("perf census: D usleep_spent", &c->usleep_where);
	lkpi_printf(ULOG_INFO_LEVEL, "perf census: D msleep n=%u req_ms=%llu\n",
	    c->msleep_calls, c->msleep_req_ms);
	lkpi_census_sites_print("perf census: D msleep_spent", &c->msleep_where);
	lkpi_printf(ULOG_INFO_LEVEL, "perf census: D mdelay n=%u req_ms=%llu\n",
	    c->mdelay_calls, c->mdelay_req_ms);
	lkpi_printf(ULOG_INFO_LEVEL, "perf census: D log printf=%u bytes=%llu\n",
	    c->printf_calls, c->printf_bytes);
}
#endif	/* CONFIG_LKPI_CENSUS */

/*
 * ------------------------------------------------------------------ */
/* the wrapped-format conversion ("%pV") the vendored printf lacks     */
/* ------------------------------------------------------------------ */

/*
 * [LNX] lib/vsprintf.c: va_format() (reached from pointer()'s 'V' case): the
 * argument of a "%pV" conversion is a `struct va_format *` carrying a format and
 * its argument list, and the conversion formats the wrapped string with the
 * wrapped arguments. It exists so an intermediary can pass a format and its
 * arguments through without copying them - the vendored driver's log helpers
 * (iwlwifi's __iwl_err/__iwl_info/__iwl_warn spell every one of their messages
 * that way) are written exactly so - and the two layers below carry no such
 * conversion: the printf the port links is a verbatim vendored tree, and on the
 * host the C library's is not printk's either. The expansion therefore lives
 * here, above whichever formatter the build selected.
 *
 * Why this is a rewrite of the format and not a walk over the argument list:
 * a va_list handed to a formatting function is the callee's copy on this ABI
 * (the caller copies it per call), so the port can never let the formatter
 * consume part of a list and continue itself. The only shape the port can
 * consume correctly is one where the wrapped conversions are the list's own
 * conversions: the scan below classifies the format for exactly that, expands
 * the ones it can, and says so once - rather than printing the pointer and a
 * literal 'V' in silence - when a format mixes "%pV" with other conversions.
 *
 * Two deliberate deviations from the kernel's conversion are recorded here so a
 * reader need not infer them: a bare "%p" prints the raw pointer (the kernel
 * hashes it; this port's board diagnostics are read for the address), and a
 * flags/width-decorated "%pV" is not decoration-padded (Linux's va_format()
 * does not pad the wrapped string either).
 */

#define	LKPI_VAF_MAX_DEPTH	4

/* format classes the scan below reports */
#define	LKPI_PV_NONE		0	/* no "%pV" at all: hand to the formatter */
#define	LKPI_PV_ONLY		1	/* only "%pV": expand */
#define	LKPI_PV_MIXED		2	/* "%pV" beside other conversions */

/*
 * Classify a format string. LKPI_PV_ONLY means the format carries at least one
 * "%pV" and no other conversion (literal characters and "%%" in between), so
 * the whole argument list belongs to wrapped conversions and the port can
 * consume it itself. A format without "%pV" is LKPI_PV_NONE whatever else it
 * carries - it is the formatter's business, and the common case.
 */
static int lkpi_pV_classify(const char *fmt)
{
	int has_wrapped = 0;
	int has_other = 0;

	for (; *fmt != '\0'; fmt++) {
		if (*fmt != '%')
			continue;
		if (fmt[1] == '%') {	/* a literal percent, not a conversion */
			fmt++;
			continue;
		}
		if (fmt[1] == 'p' && fmt[2] == 'V') {
			has_wrapped = 1;
			fmt += 2;
		} else {
			has_other = 1;
		}
	}
	if (!has_wrapped)
		return LKPI_PV_NONE;
	return has_other ? LKPI_PV_MIXED : LKPI_PV_ONLY;
}

/*
 * Emit a literal range of a format, collapsing "%%" to "%". Returns the number
 * of characters the range contributes (the caller's length accounting has to
 * stay right even when the line buffer runs out), writing only what fits. The
 * run is terminated so that a literal tail - a range emitted after the last
 * conversion - leaves a printable string behind.
 */
static size_t lkpi_lit_emit(char *buf, size_t size, size_t used,
    const char *s, size_t n)
{
	size_t emitted = 0;

	while (n > 0) {
		char c = *s++;

		n--;
		if (c == '%' && n > 0 && *s == '%') {
			s++;
			n--;
		}
		if (used + emitted < size)
			buf[used + emitted] = c;
		emitted++;
	}
	if (used + emitted < size)
		buf[used + emitted] = '\0';
	return emitted;
}

/* the one-time note a mixed format earns (see the class comment above) */
static void lkpi_pV_note(const char *fmt)
{
	static int said;
	char line[192];

	if (said || lkpi_sink == NULL)
		return;
	said = 1;
	snprintf(line, sizeof(line),
	    "printk: \"%%pV\" not expanded (unsupported format shape): %s",
	    fmt != NULL ? fmt : "(null)");
	lkpi_sink(ULOG_WARNING_LEVEL, line);
}

static int lkpi_vformat(char *buf, size_t size, const char *fmt, va_list ap,
    unsigned depth)
{
	size_t used = 0;
	const char *seg = fmt;
	int cls;

	if (fmt == NULL)
		return 0;

	/*
	 * The one producer with a conversion before the wrapped one: the debug
	 * path writes the function's own name there
	 * (wireless-drivers/iwlwifi/iwl-debug.c: __iwl_dbg's "%s %pV", whose first
	 * argument is the caller's function string, not a struct va_format).
	 * The prefix is consumed here - a value this function owns, unlike the
	 * formatter's own consumption, which would restart the list - and the
	 * rest is classified and expanded as usual.
	 */
	if (fmt[0] == '%' && fmt[1] == 's') {
		const char *prefix = va_arg(ap, const char *);
		int n = snprintf(buf, size, "%s",
		    prefix != NULL ? prefix : "(null)");

		if (n < 0)
			return 0;
		used += (size_t)n;
		fmt += 2;
		seg = fmt;
	}

	cls = lkpi_pV_classify(fmt);
	if (cls == LKPI_PV_NONE)
		return (int)used + vsnprintf(used < size ? buf + used : buf,
		    used < size ? size - used : 0, fmt, ap);
	if (cls != LKPI_PV_ONLY || depth > LKPI_VAF_MAX_DEPTH) {
		lkpi_pV_note(fmt);
		return (int)used + vsnprintf(used < size ? buf + used : buf,
		    used < size ? size - used : 0, fmt, ap);
	}

	for (;;) {
		const char *hit;

		/* the next wrapped conversion in the rest of the format */
		for (hit = seg; *hit != '\0'; hit++) {
			if (*hit != '%')
				continue;
			if (hit[1] == '%') {	/* a literal percent */
				hit++;
				continue;
			}
			break;	/* the conversion: the scan above proved it is "%pV" */
		}
		if (*hit == '\0') {
			used += lkpi_lit_emit(buf, size, used, seg,
			    strlen(seg));
			return (int)used;
		}

		/* the literal run before it */
		used += lkpi_lit_emit(buf, size, used, seg,
		    (size_t)(hit - seg));

		/* its argument: a wrapped format, formatted with its own list
		 * (va_copy, as the kernel's va_format() does - the caller keeps
		 * using its va_format after the log call) */
		{
			struct va_format *vaf = va_arg(ap, struct va_format *);
			va_list inner;
			int n;

			if (vaf == NULL || vaf->fmt == NULL) {
				/* nothing to expand: leave a printable string */
				if (used < size)
					buf[used] = '\0';
				return (int)used;
			}
			va_copy(inner, *vaf->va);
			n = lkpi_vformat(
			    used < size ? buf + used : buf,
			    used < size ? size - used : 0,
			    vaf->fmt, inner, depth + 1);
			va_end(inner);
			if (n > 0)
				used += (size_t)n;
		}
		seg = hit + 3;	/* past the "%pV" */
	}
}

/*
 * Assemble one line and hand it to the sink. The buffer is bounded on purpose: a log
 * line is a diagnostic, and a driver that formats more than this loses the tail of a
 * line rather than the line. The level travels with the line so the sink can filter
 * (the sink owns the threshold; this component only states what the call site meant).
 */
static int lkpi_vlog(ulog_level_t level, const char *fmt, va_list ap)
{
	char line[256];
	int n;
	int guarded;

	if (lkpi_sink == NULL)
		return 0;

	guarded = lkpi_log_guard_take();
	if (!guarded)
		return 0;

	n = lkpi_vformat(line, sizeof(line), fmt, ap, 0);
#ifdef CONFIG_LKPI_CENSUS
	lkpi_core_census_state.printf_calls++;
	if (n > 0)
		lkpi_core_census_state.printf_bytes += (uint64_t)n;
#endif
	lkpi_sink(level, line);
	lkpi_log_guard_give(guarded);
	return n;
}

#ifdef CONFIG_LKPI_MEMCMP_TRACE
/*
 * Who calls lkpi_printf.  The memcmp census named the C library's compare but
 * not its caller's caller; a message storm that pays a sink filter per line is
 * named by the return address of the formatting call itself.
 */
#define LKPI_PRINTF_SITES	8u

static struct lkpi_printf_site lkpi_printf_sites[LKPI_PRINTF_SITES];
static unsigned long lkpi_printf_calls;

void
lkpi_printf_trace_reset(void)
{
	unsigned int i;

	for (i = 0u; i < LKPI_PRINTF_SITES; i++) {
		lkpi_printf_sites[i].ra = NULL;
		lkpi_printf_sites[i].calls = 0u;
	}
	lkpi_printf_calls = 0u;
}

unsigned int
lkpi_printf_trace_get(struct lkpi_printf_site *out, unsigned int max,
    unsigned long *calls)
{
	unsigned int i;

	*calls = lkpi_printf_calls;
	for (i = 0u; i < LKPI_PRINTF_SITES && i < max; i++)
		out[i] = lkpi_printf_sites[i];
	return i;
}

static void
lkpi_printf_trace_note(void *ra)
{
	unsigned int i;

	for (i = 0u; i < LKPI_PRINTF_SITES; i++) {
		if (lkpi_printf_sites[i].ra == ra) {
			lkpi_printf_sites[i].calls++;
			break;
		}
		if (lkpi_printf_sites[i].ra == NULL) {
			lkpi_printf_sites[i].ra = ra;
			lkpi_printf_sites[i].calls = 1u;
			break;
		}
	}
	lkpi_printf_calls++;
}
#endif

int lkpi_printf(ulog_level_t level, const char *fmt, ...)
{
	va_list ap;
	int n;

#ifdef CONFIG_LKPI_MEMCMP_TRACE
	lkpi_printf_trace_note(__builtin_return_address(0));
#endif
	va_start(ap, fmt);
	n = lkpi_vlog(level, fmt, ap);
	va_end(ap);
	return n;
}

void lkpi_dev_printk(struct device *dev, ulog_level_t level, const char *fmt, ...)
{
	char line[256];
	va_list ap;
	int n;
	int guarded;

	if (lkpi_sink == NULL)
		return;

	guarded = lkpi_log_guard_take();
	if (!guarded)
		return;

	n = snprintf(line, sizeof(line), "%s: ", dev_name(dev));
	if (n < 0) {
		lkpi_log_guard_give(guarded);
		return;
	}

	va_start(ap, fmt);
	(void)lkpi_vformat(line + n, sizeof(line) - (size_t)n, fmt, ap, 0);
	va_end(ap);

	lkpi_sink(level, line);
	lkpi_log_guard_give(guarded);
}

/*
 * A fatal condition: say what happened and stop the image. The stop is abort(): on the
 * board that is the freestanding libc's park (a print and a loop), on a host build the
 * C library's abort, and either way the caller's contract - "this cannot continue" -
 * holds without the component knowing which world it runs in.
 */
void lkpi_fatal(const char *what)
{
	lkpi_printf(ULOG_CRITICAL_LEVEL, "lkpi: fatal: %s\n",
	    what != NULL ? what : "(unspecified)");
	abort();
}

/* ------------------------------------------------------------------ */
/* two kernel helpers the face declares and the core owns              */
/* ------------------------------------------------------------------ */

/*
 * simple_strtoul ([LNX] include/linux/kernel.h): the permissive integer parser
 * the kernel keeps beside its stricter kstrto* family. The contract header
 * declares it (linuxkpi_core.h), so its body lives here with the rest of the
 * service core. It parses in place, honours a base of 0 or 16 with the 0x
 * prefix, and always reports where it stopped - the vendored callers use that
 * end pointer to walk a comma-separated list, which is why a parse that stops
 * early must still set it.
 */
unsigned long simple_strtoul(const char *cp, char **endp, unsigned int base)
{
	unsigned long result = 0UL;

	if (cp == NULL) {
		if (endp != NULL) {
			*endp = NULL;
		}
		return 0UL;
	}

	if (base == 0U) {
		if (cp[0] == '0' && (cp[1] == 'x' || cp[1] == 'X')) {
			base = 16U;
			cp += 2;
		} else if (cp[0] == '0') {
			base = 8U;
			cp += 1;
		} else {
			base = 10U;
		}
	} else if (base == 16U && cp[0] == '0' && (cp[1] == 'x' || cp[1] == 'X')) {
		cp += 2;
	}

	for (;; cp++) {
		unsigned char c = (unsigned char)*cp;
		unsigned long value;

		if (c >= '0' && c <= '9') {
			value = (unsigned long)(c - '0');
		} else if (c >= 'a' && c <= 'z') {
			value = (unsigned long)(c - 'a') + 10UL;
		} else if (c >= 'A' && c <= 'Z') {
			value = (unsigned long)(c - 'A') + 10UL;
		} else {
			break;
		}
		if (value >= (unsigned long)base) {
			break;
		}
		result = result * (unsigned long)base + value;
	}

	if (endp != NULL) {
		*endp = (char *)cp;
	}

	return result;
}

/*
 * seq_printf ([LNX] include/linux/seq_file.h): the face declares it because the
 * vendored debug headers expand it from their own logging macros, and it has no
 * body on this port because the whole /proc surface is compiled out. The
 * vendored callers are register and reserved-page dumps, so the information has
 * exactly one place to go here: the console log the rest of the port writes to.
 * The formatting is bounded, so a dump cannot overflow the log line.
 */
void seq_printf(struct seq_file *m, const char *fmt, ...)
{
	char line[256];
	va_list ap;

	(void)m;

	va_start(ap, fmt);
	(void)vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);

	lkpi_printf(ULOG_INFO_LEVEL, "%s", line);
}

/* ------------------------------------------------------------------ */
/* allocation                                                          */
/* ------------------------------------------------------------------ */

/*
 * Every block carries a header with its size and a magic. The size is what the heap may
 * want back on free and what a diagnostic wants to report; the magic turns a free of a
 * foreign or already-released pointer into a named refusal instead of heap corruption.
 */
struct lkpi_mem_hdr {
	uint32_t	magic;
	uint32_t	size;
};

#define	LKPI_MEM_MAGIC	0x49504b4cu	/* "LKPI" */

void *lkpi_kmem_alloc(size_t size, int flags, bool zero)
{
	struct lkpi_mem_hdr *hdr;
	void *p;

	/* The flags select wait-or-fail upstream; this heap never waits, so they are
	 * accepted and ignored rather than silently changing the size. */
	(void)flags;

	if (size == 0)
		return NULL;

	hdr = osMemoryAlloc(sizeof(*hdr) + size);
	if (hdr == NULL)
		return NULL;

	hdr->magic = LKPI_MEM_MAGIC;
	hdr->size = (uint32_t)size;

	p = (void *)(hdr + 1);
	if (zero)
		memset(p, 0, size);
	return p;
}

void lkpi_kmem_free(const void *ptr)
{
	struct lkpi_mem_hdr *hdr;

	if (ptr == NULL)
		return;

	hdr = ((struct lkpi_mem_hdr *)ptr) - 1;
	if (hdr->magic != LKPI_MEM_MAGIC) {
		lkpi_printf(ULOG_INFO_LEVEL, "lkpi: free of a pointer this allocator never handed out\n");
		return;
	}
	hdr->magic = 0;
	osMemoryFree(hdr);
}

/*
 * The size this heap handed out for a block, read from the block's own header. It
 * is what lets the interface's reallocating and clearing forms (krealloc,
 * kfree_sensitive - linuxkpi_compat.c) preserve or wipe exactly the old bytes
 * without a second allocator or a size argument from the caller. Zero for NULL and
 * for a pointer this heap never handed out, which makes those callers take the
 * "nothing to preserve/clear" path rather than read a foreign header.
 */
size_t lkpi_kmem_size(const void *ptr)
{
	const struct lkpi_mem_hdr *hdr;

	if (ptr == NULL)
		return 0;

	hdr = ((const struct lkpi_mem_hdr *)ptr) - 1;
	if (hdr->magic != LKPI_MEM_MAGIC)
		return 0;
	return hdr->size;
}

/* ------------------------------------------------------------------ */
/* time and delays                                                     */
/* ------------------------------------------------------------------ */

/*
 * The tick is the time base (1 kHz on the board: HZ in the contract header).
 * `jiffies` is the interface's clock variable; the platform tick hook calls
 * lkpi_tick_advance() once per tick, so a read is a memory read of the same
 * tick count the conversions were always written against.  It starts at 0
 * when the image boots, exactly like the interface's, and is not reset later
 * (a reset would move the clock backwards under every armed timer).
 */
volatile unsigned long jiffies;

/*
 * retain: the platform tick hook references this through a weak symbol (an
 * image without the component must still link), and a weak reference does not
 * keep a section under --gc-sections.  Without the attribute the definition was
 * discarded, the weak pointer resolved to NULL, the CMSIS weak default
 * vApplicationTickHook ran instead, and jiffies stayed 0 - mac80211's MLME
 * timer then re-armed at the 1 ms clamp 19,501 times in 20 s and the assoc
 * never left (2026-11-11 C5-open).
 */
__attribute__((retain)) void lkpi_tick_advance(void)
{
	jiffies = jiffies + 1ul;
}

unsigned long lkpi_jiffies(void)
{
	return jiffies;
}

ktime_t lkpi_ktime_get(void)
{
	return (ktime_t)jiffies * 1000000LL;
}

/*
 * Delays. The kernel's only wait primitive is the tick, so every delay here rounds up
 * to whole ticks: a sub-millisecond delay therefore costs one millisecond on a 1 kHz
 * tick. That is the safe direction (a delay never returns early) and it is recorded:
 * a poll loop written for microseconds runs slower, not wrong.
 */
void lkpi_udelay(unsigned int us)
{
#ifdef CONFIG_LKPI_CENSUS
	uint64_t t0;
#endif

	if (us == 0)
		return;
#ifdef CONFIG_LKPI_CENSUS
	t0 = lkpi_census_now_ns();
#endif
	(void)osDelay(1);
#ifdef CONFIG_LKPI_CENSUS
	lkpi_core_census_state.udelay_calls++;
	lkpi_core_census_state.udelay_req_us += us;
	lkpi_census_sites_add(&lkpi_core_census_state.udelay_where,
	    __builtin_return_address(0), lkpi_census_now_ns() - t0);
#endif
}

void lkpi_mdelay(unsigned int ms)
{

	if (ms == 0)
		return;
	(void)osDelay(ms);
#ifdef CONFIG_LKPI_CENSUS
	lkpi_core_census_state.mdelay_calls++;
	lkpi_core_census_state.mdelay_req_ms += ms;
#endif
}

void lkpi_usleep_range(unsigned int min_us, unsigned int max_us)
{
	unsigned int ms;
#ifdef CONFIG_LKPI_CENSUS
	uint64_t t0;
#endif

	(void)max_us;
	if (min_us == 0)
		return;
	ms = (min_us + 999u) / 1000u;
#ifdef CONFIG_LKPI_CENSUS
	t0 = lkpi_census_now_ns();
#endif
	(void)osDelay(ms == 0 ? 1u : ms);
#ifdef CONFIG_LKPI_CENSUS
	lkpi_core_census_state.usleep_calls++;
	lkpi_core_census_state.usleep_req_us += min_us;
	lkpi_census_sites_add(&lkpi_core_census_state.usleep_where,
	    __builtin_return_address(0), lkpi_census_now_ns() - t0);
#endif
}

void lkpi_msleep(unsigned int ms)
{
#ifdef CONFIG_LKPI_CENSUS
	uint64_t t0;
#endif

	if (ms == 0)
		return;
#ifdef CONFIG_LKPI_CENSUS
	t0 = lkpi_census_now_ns();
#endif
	(void)osDelay(ms);
#ifdef CONFIG_LKPI_CENSUS
	lkpi_core_census_state.msleep_calls++;
	lkpi_core_census_state.msleep_req_ms += ms;
	lkpi_census_sites_add(&lkpi_core_census_state.msleep_where,
	    __builtin_return_address(0), lkpi_census_now_ns() - t0);
#endif
}

/* ------------------------------------------------------------------ */
/* atomics, random and string helpers                                  */
/* ------------------------------------------------------------------ */

void lkpi_atomic_inc(atomic_t *v)
{
	(void)__atomic_add_fetch(&v->counter, 1, __ATOMIC_SEQ_CST);
}

void lkpi_atomic_dec(atomic_t *v)
{
	(void)__atomic_sub_fetch(&v->counter, 1, __ATOMIC_SEQ_CST);
}

void lkpi_atomic_add(int i, atomic_t *v)
{
	(void)__atomic_add_fetch(&v->counter, i, __ATOMIC_SEQ_CST);
}

void lkpi_atomic_sub(int i, atomic_t *v)
{
	(void)__atomic_sub_fetch(&v->counter, i, __ATOMIC_SEQ_CST);
}

int lkpi_atomic_inc_return(atomic_t *v)
{
	return __atomic_add_fetch(&v->counter, 1, __ATOMIC_SEQ_CST);
}

int lkpi_atomic_dec_return(atomic_t *v)
{
	return __atomic_sub_fetch(&v->counter, 1, __ATOMIC_SEQ_CST);
}

int lkpi_atomic_dec_and_test(atomic_t *v)
{
	return __atomic_sub_fetch(&v->counter, 1, __ATOMIC_SEQ_CST) == 0;
}

/*
 * A xorshift stream seeded from the tick. Good enough for the identifiers and jitter
 * this component asks for; not a cryptographic source, and nothing here claims to be.
 */
unsigned int lkpi_random_u32(void)
{
	static uint32_t state;

	if (state == 0)
		state = (uint32_t)osKernelGetTickCount() ^ 0x9e3779b9u;
	state ^= state << 13;
	state ^= state >> 17;
	state ^= state << 5;
	return state;
}

unsigned int get_random_int(void)
{
	return lkpi_random_u32();
}

/* [LNX] include/linux/random.h: the byte filler netdev_rss_key_fill() and the
 * stack's address randomisation call.  Filled from the component's xorshift
 * stream; the same caveat as above applies (identifiers and jitter, not
 * cryptography). */
void get_random_bytes(void *buf, size_t len)
{
	u8 *out = buf;
	size_t i;

	if (out == NULL)
		return;
	for (i = 0; i < len; i++)
		out[i] = (u8)(lkpi_random_u32() >> ((i & 3u) * 8u));
}

int lkpi_strcasecmp(const char *a, const char *b)
{
	int ca, cb;

	for (;; a++, b++) {
		ca = (unsigned char)*a;
		cb = (unsigned char)*b;
		if (ca >= 'A' && ca <= 'Z')
			ca += 'a' - 'A';
		if (cb >= 'A' && cb <= 'Z')
			cb += 'a' - 'A';
		if (ca != cb)
			return ca - cb;
		if (ca == 0)
			return 0;
	}
}

char *lkpi_strnstr(const char *haystack, const char *needle, size_t len)
{
	size_t nlen = strlen(needle);

	if (nlen == 0)
		return (char *)haystack;

	for (; len >= nlen && *haystack != '\0'; haystack++, len--) {
		if (*haystack == *needle && memcmp(haystack, needle, nlen) == 0)
			return (char *)haystack;
	}
	return NULL;
}

/* ------------------------------------------------------------------ */
/* mutexes                                                             */
/* ------------------------------------------------------------------ */

static struct lkpi_mutex_shell *lkpi_mutex_of(struct mutex *m)
{
	return (struct lkpi_mutex_shell *)(void *)m->_storage;
}

void lkpi_mutex_init(struct mutex *m)
{
	struct lkpi_mutex_shell *s = lkpi_mutex_of(m);

	memset(m->_storage, 0, sizeof(m->_storage));
	/* A non-recursive mutex, as the interface's mutex is: taking it twice from
	 * one context is a bug in the caller, and it stays visible as one. */
	s->id = osMutexNew(NULL);
	s->inited = (s->id != NULL) ? 1u : 0u;
}

void lkpi_mutex_destroy(struct mutex *m)
{
	struct lkpi_mutex_shell *s = lkpi_mutex_of(m);

	if (s->inited && s->id != NULL)
		(void)osMutexDelete(s->id);
	s->id = NULL;
	s->inited = 0;
	s->locked = 0;
}

#if defined(LKPI_JOIN_TRACE)
/* defined with the workqueues below; the stuck-lock print names it */
static struct work_struct *lkpi_wq_current_work;
#endif

void lkpi_mutex_lock(struct mutex *m)
{
	struct lkpi_mutex_shell *s = lkpi_mutex_of(m);

	if (s->id == NULL) {
		/* A mutex used before init_completion-style initialisation: create it
		 * here rather than corrupt the slot, and say so once. */
		s->id = osMutexNew(NULL);
		s->inited = (s->id != NULL) ? 1u : 0u;
	}
#if defined(LKPI_JOIN_TRACE)
	{
		/*
		 * A driver mutex is held across host commands, and every command's
		 * completion runs on the receive context.  A hold that does not
		 * clear is therefore the one shape a wait-for-completion inside it
		 * cannot escape, so the *stuck* acquire is what has to speak - a
		 * print after the acquire would never run.  The owner and the
		 * waiter name the two contexts trading the lock.
		 */
		static unsigned int said;

		if (osMutexAcquire(s->id, 1000u) != osOK) {
			if (said < 8u) {
#if defined(CMSIS2_BACKEND_FREERTOS)
				osThreadId_t owner = osMutexGetOwner(s->id);
#else
				/* the ThreadX CMSIS facade does not carry the
				 * owner query; the waiter and the work body still
				 * name the two contexts. */
				osThreadId_t owner = NULL;
#endif

				said++;
				lkpi_printf(ULOG_ERROR_LEVEL,
				    "lkpi: mutex stuck lock=%p owner=%p (%s) "
				    "waiter=%p ra=%p work=%p fn=%p\n", (void *)m,
				    (void *)owner,
				    owner != NULL ? osThreadGetName(owner) : "-",
				    (void *)osThreadGetId(),
				    __builtin_return_address(0),
				    (void *)lkpi_wq_current_work,
				    lkpi_wq_current_work != NULL ?
				    (void *)lkpi_wq_current_work->func : NULL);
			}
			(void)osMutexAcquire(s->id, osWaitForever);
		}
	}
#else
	(void)osMutexAcquire(s->id, osWaitForever);
#endif
	s->locked = 1;
}

void lkpi_mutex_unlock(struct mutex *m)
{
	struct lkpi_mutex_shell *s = lkpi_mutex_of(m);

	s->locked = 0;
	(void)osMutexRelease(s->id);
}

int lkpi_mutex_trylock(struct mutex *m)
{
	struct lkpi_mutex_shell *s = lkpi_mutex_of(m);

	if (s->id == NULL)
		return 0;
	if (osMutexAcquire(s->id, 0) != osOK)
		return 0;
	s->locked = 1;
	return 1;
}

int lkpi_mutex_is_locked(struct mutex *m)
{
	return lkpi_mutex_of(m)->locked != 0;
}

/* ------------------------------------------------------------------ */
/* spinlocks: interrupt-masking sections                               */
/* ------------------------------------------------------------------ */

/*
 * The contract's spinlocks are the port's critical section, not a mutex: the section
 * excludes every other context on this single-core target, which is what a completion
 * context needs and what a blocking lock could never give it. The no-flags pair parks
 * the saved state in the lock; the irqsave pair carries it in the caller's flags.
 */
#if defined(LKPI_USERSPACE)
/*
 * Host locks are one atomic owner word plus the owner's recursion count.  A
 * zeroed object is the unlocked state (DEFINE_SPINLOCK and zero-allocated
 * objects need no constructor), and a thread that re-enters its own lock
 * increments its depth instead of deadlocking as the old process-wide
 * critical section allowed it to.  Contended waiters spin briefly and then
 * yield, so the lock never sleeps while a KPI section is open.
 */
static _Thread_local unsigned int lkpi_spin_token;
static unsigned int lkpi_spin_next_token;

static unsigned int
lkpi_spin_self(void)
{
	if (lkpi_spin_token == 0u) {
		unsigned int id;

		id = __atomic_add_fetch(&lkpi_spin_next_token, 1u,
		    __ATOMIC_RELAXED);
		if (id == 0u)
			id = __atomic_add_fetch(&lkpi_spin_next_token, 1u,
			    __ATOMIC_RELAXED);
		lkpi_spin_token = id;
	}
	return lkpi_spin_token;
}

static inline void
lkpi_spin_relax(void)
{
#if defined(__x86_64__) || defined(__i386__)
	__asm__ __volatile__("pause" ::: "memory");
#elif defined(__aarch64__)
	__asm__ __volatile__("yield" ::: "memory");
#else
	__asm__ __volatile__("" ::: "memory");
#endif
}

static void
lkpi_spin_take(spinlock_t *l)
{
	unsigned int me = lkpi_spin_self();
	unsigned int spins = 0u;

	for (;;) {
		unsigned int owner = __atomic_load_n(&l->_owner,
		    __ATOMIC_RELAXED);

		if (owner == me) {
			l->_depth++;
			return;
		}
		if (owner == 0u) {
			unsigned int zero = 0u;

			if (__atomic_compare_exchange_n(&l->_owner, &zero, me,
			    false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
				l->_depth = 1u;
				return;
			}
		}
		if (++spins < 4096u) {
			lkpi_spin_relax();
			continue;
		}
		{
			(void)osThreadYield();
			spins = 0u;
		}
	}
}

void lkpi_spin_lock(spinlock_t *l)
{
	lkpi_spin_take(l);
}

void lkpi_spin_unlock(spinlock_t *l)
{
	if (l->_depth == 0u)
		return;
	if (--l->_depth != 0u)
		return;
	__atomic_store_n(&l->_owner, 0u, __ATOMIC_RELEASE);
}

unsigned long long lkpi_spin_lock_irqsave(spinlock_t *l)
{
	lkpi_spin_take(l);
	return 0ULL;
}

void lkpi_spin_unlock_irqrestore(spinlock_t *l, unsigned long long flags)
{
	(void)flags;
	lkpi_spin_unlock(l);
}

int lkpi_spin_trylock(spinlock_t *l)
{
	unsigned int me = lkpi_spin_self();
	unsigned int zero = 0u;

	if (!__atomic_compare_exchange_n(&l->_owner, &zero, me, false,
	    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
		return 0;
	l->_depth = 1u;
	return 1;
}
#else
void lkpi_spin_lock(spinlock_t *l)
{
	l->_daif = (unsigned long long)osCriticalEnter();
}

void lkpi_spin_unlock(spinlock_t *l)
{
	os_critical_state_t state = (os_critical_state_t)l->_daif;

	l->_daif = 0;
	osCriticalExit(state);
}

unsigned long long lkpi_spin_lock_irqsave(spinlock_t *l)
{
	(void)l;
	return (unsigned long long)osCriticalEnter();
}

void lkpi_spin_unlock_irqrestore(spinlock_t *l, unsigned long long flags)
{
	(void)l;
	osCriticalExit((os_critical_state_t)flags);
}

int lkpi_spin_trylock(spinlock_t *l)
{
	lkpi_spin_lock(l);
	return 1;
}
#endif

/* ------------------------------------------------------------------ */
/* completion                                                          */
/* ------------------------------------------------------------------ */

static struct lkpi_mutex_shell *lkpi_c_mtx(struct completion *c)
{
	return (struct lkpi_mutex_shell *)(void *)c->_mtx;
}

static struct lkpi_cv_shell *lkpi_c_cv(struct completion *c)
{
	return (struct lkpi_cv_shell *)(void *)c->_cv;
}

void lkpi_completion_init(struct completion *c)
{
	struct lkpi_cv_shell *cv = lkpi_c_cv(c);

	memset(c->_mtx, 0, sizeof(c->_mtx));
	memset(c->_cv, 0, sizeof(c->_cv));
	c->done = 0;

	/* The mutex goes through the shared shell implementation; the condition is a
	 * counting semaphore with one permit, which is what makes a completion both
	 * consumable once and idempotent when it was already signalled. */
	lkpi_mutex_init((struct mutex *)c->_mtx);
	cv->sem = osSemaphoreNew(1u, 0u, NULL);
	cv->inited = (cv->sem != NULL) ? 1u : 0u;
}

void lkpi_completion_destroy(struct completion *c)
{
	struct lkpi_cv_shell *cv = lkpi_c_cv(c);

	if (cv->inited && cv->sem != NULL)
		(void)osSemaphoreDelete(cv->sem);
	cv->sem = NULL;
	cv->inited = 0;
	lkpi_mutex_destroy((struct mutex *)c->_mtx);
}

void lkpi_completion_reinit(struct completion *c)
{
	struct lkpi_cv_shell *cv = lkpi_c_cv(c);
	struct lkpi_mutex_shell *m = lkpi_c_mtx(c);

	/* Drain a permit left over from the previous round, then start over. */
	while (osSemaphoreAcquire(cv->sem, 0) == osOK)
		;
	(void)osMutexAcquire(m->id, osWaitForever);
	c->done = 0;
	(void)osMutexRelease(m->id);
}

void lkpi_complete(struct completion *c)
{
	struct lkpi_mutex_shell *m = lkpi_c_mtx(c);

	(void)osMutexAcquire(m->id, osWaitForever);
	if (c->done == 0) {
		c->done = 1;
		(void)osSemaphoreRelease(lkpi_c_cv(c)->sem);
	}
	(void)osMutexRelease(m->id);
}

/*
 * complete_all(): the marker is sticky, so every waiter - the ones already asleep and
 * every one that comes later - passes, and none of them consumes it. Only reinit clears
 * it, which is exactly the interface's semantics.
 */
void lkpi_complete_all(struct completion *c)
{
	struct lkpi_mutex_shell *m = lkpi_c_mtx(c);

	(void)osMutexAcquire(m->id, osWaitForever);
	c->done = LKPI_COMPLETION_STICKY;
	(void)osSemaphoreRelease(lkpi_c_cv(c)->sem);
	(void)osMutexRelease(m->id);
}

void complete(struct completion *c)
{
	lkpi_complete(c);
}

void complete_all(struct completion *c)
{
	lkpi_complete_all(c);
}

static int lkpi_completion_consume(struct completion *c)
{
	struct lkpi_mutex_shell *m = lkpi_c_mtx(c);
	int got = 0;

	(void)osMutexAcquire(m->id, osWaitForever);
	if (c->done != 0) {
		if (c->done != LKPI_COMPLETION_STICKY)
			c->done = 0;
		got = 1;
	}
	(void)osMutexRelease(m->id);
	return got;
}

void lkpi_wait_for_completion(struct completion *c)
{
	struct lkpi_cv_shell *cv = lkpi_c_cv(c);

	for (;;) {
		if (lkpi_completion_consume(c))
			return;
#if defined(LKPI_JOIN_TRACE)
		{
			/*
			 * The wait is unbounded by design (a host command's completion
			 * is the only release), so a lost completion is a silent hang.
			 * The bounded probe keeps the semantics - it re-arms the same
			 * wait - and makes a stuck one speak once.
			 */
			static unsigned int said;

			if (osSemaphoreAcquire(cv->sem, 2000u) != osOK) {
				if (said < 8u) {
					said++;
					lkpi_printf(ULOG_ERROR_LEVEL,
					    "lkpi: completion wait >2000 ms c=%p "
					    "thread=%p\n", (void *)c,
					    (void *)osThreadGetId());
				}
				continue;
			}
		}
#else
		(void)osSemaphoreAcquire(cv->sem, osWaitForever);
#endif
	}
}

unsigned long lkpi_wait_for_completion_timeout(struct completion *c,
					       unsigned long timeout)
{
	struct lkpi_cv_shell *cv = lkpi_c_cv(c);
	unsigned long deadline = lkpi_jiffies() + timeout;

	for (;;) {
		unsigned long now;

		if (lkpi_completion_consume(c))
			return (deadline > lkpi_jiffies()) ?
			    (deadline - lkpi_jiffies()) : 1ul;

		now = lkpi_jiffies();
		if (time_after_eq(now, deadline))
			return 0;
		(void)osSemaphoreAcquire(cv->sem, (uint32_t)(deadline - now));
	}
}

int lkpi_try_wait_for_completion(struct completion *c)
{
	return lkpi_completion_consume(c);
}

int lkpi_completion_done(const struct completion *c)
{
	return c->done != 0;
}

/* ------------------------------------------------------------------ */
/* workqueues                                                          */
/* ------------------------------------------------------------------ */

#define	LKPI_WQ_DEPTH		32
#define	LKPI_WQ_STACK_SIZE	8192

struct lkpi_wq_impl {
	osThreadId_t		thread;
	osMessageQueueId_t	mq;
#if defined(LKPI_USERSPACE)
	/*
	 * The host executor uses a small locked ring instead of a CMSIS
	 * message queue.  The worker drains the ring until it is empty and only
	 * sleeps on the wake semaphore then, so work queued while the callback
	 * is running does not need a futex wake and a producer burst needs one
	 * wake at most.
	 */
	osSemaphoreId_t		wake;
	struct work_struct	*ring[LKPI_WQ_DEPTH];
	unsigned int		ring_head;
	unsigned int		ring_tail;
	unsigned int		ring_count;
	int			worker_idle;
#endif
	char			name[24];
	unsigned long		runs;
	unsigned long		refused;
	unsigned int		busy;
	void			*cur;
};

/* every live queue, for the per-queue service account (creation order) */
#define	LKPI_WQ_REG_MAX		8
static struct lkpi_wq_impl *lkpi_wq_reg[LKPI_WQ_REG_MAX];
static unsigned int lkpi_wq_reg_n;

struct workqueue_struct *lkpi_system_wq;

static struct lkpi_wq_stats lkpi_wq_stats_state;

/*
 * Workqueue and tasklet state have one lock of their own.  On the host this
 * is a per-lock spinlock (LKPI_USERSPACE) rather than the process-wide
 * osCriticalEnter() lock; on the single-core targets it remains the same
 * interrupt-masking section as before.
 */
static spinlock_t lkpi_work_lock;

static struct lkpi_wq_impl *lkpi_wq_of(struct workqueue_struct *wq)
{
	return (struct lkpi_wq_impl *)wq->_wq;
}

#if defined(LKPI_JOIN_TRACE)
/*
 * The body a worker thread is running right now.  A worker that deadlocks
 * holding a driver mutex is otherwise anonymous - the stuck-lock print names
 * the thread, and this names what it was executing.
 */
static struct work_struct *lkpi_wq_current_work;
#endif

void lkpi_work_init(struct work_struct *w, void (*func)(struct work_struct *))
{
	memset(w, 0, sizeof(*w));
	w->func = func;
}

/*
 * What a worker thread is executing right now, as an opaque pointer to the
 * function, or NULL when the executor is idle.  A join that stalls while a
 * driver mutex is held is otherwise anonymous: the stuck-lock print names the
 * owner, and this names the body the owner is inside (that is how a
 * self-lock's second caller was identified).  The accessor exists unconditionally
 * so a case can read it in any image; without the trace build it answers NULL.
 */
void *lkpi_wq_current_work_func(void)
{
#if defined(LKPI_JOIN_TRACE)
	return lkpi_wq_current_work != NULL ?
	    (void *)lkpi_wq_current_work->func : NULL;
#else
	return NULL;
#endif
}

void lkpi_delayed_work_init(struct delayed_work *dw,
			    void (*func)(struct work_struct *))
{
	memset(dw, 0, sizeof(*dw));
	lkpi_work_init(&dw->work, func);
}

/*
 * The worker: one thread per queue, a FIFO of work pointers. The queued flag is cleared
 * with the queue's lock held and before the callback runs, so a queue_work() racing with
 * the callback is either rejected (still queued) or accepted (already cleared) - never
 * lost.
 */
static void lkpi_worker_entry(void *arg)
{
	struct lkpi_wq_impl *impl = arg;
	struct work_struct *w;

	for (;;) {
#if defined(LKPI_USERSPACE)
		for (;;) {
			unsigned long long state;

			state = lkpi_spin_lock_irqsave(&lkpi_work_lock);
			if (impl->ring_count == 0u) {
				impl->worker_idle = 1;
				lkpi_wq_stats_state.queue_depth = 0u;
				lkpi_spin_unlock_irqrestore(&lkpi_work_lock,
				    state);
				(void)osSemaphoreAcquire(impl->wake,
				    osWaitForever);
				continue;
			}
			w = impl->ring[impl->ring_head];
			impl->ring_head =
			    (impl->ring_head + 1u) % LKPI_WQ_DEPTH;
			impl->ring_count--;
			impl->worker_idle = 0;
			lkpi_wq_stats_state.queue_depth = impl->ring_count;

			w->wk_queued = 0;
			if (w->wk_cancelled != 0) {
				/* cancel_work_sync() named this item before the
				 * worker reached it: consume the arm, do not
				 * run the body. */
				w->wk_cancelled = 0;
				w->wk_running = 0;
				lkpi_spin_unlock_irqrestore(&lkpi_work_lock,
				    state);
				continue;
			}
			w->wk_running = 1;
			impl->busy = 1;
			impl->cur = w;
			lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);
			break;
		}
#else
		if (osMessageQueueGet(impl->mq, &w, NULL, osWaitForever) != osOK)
			continue;
		if (w == NULL)
			return;		/* shutdown sentinel */

		unsigned long long state =
		    lkpi_spin_lock_irqsave(&lkpi_work_lock);

		w->wk_queued = 0;
		if (w->wk_cancelled != 0) {
			/* cancel_work_sync() named this item before the worker
			 * reached it: consume the arm, do not run the body. */
			w->wk_cancelled = 0;
			w->wk_running = 0;
			lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);
			continue;
		}
		w->wk_running = 1;
		impl->busy = 1;
		impl->cur = w;
		lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);
#endif

#if defined(LKPI_JOIN_TRACE)
		lkpi_wq_current_work = w;
#endif
		if (w->func != NULL)
			w->func(w);
#if defined(LKPI_JOIN_TRACE)
		lkpi_wq_current_work = NULL;
#endif
		/*
		 * The callback may free the object that contains this work item:
		 * a self-freeing work is a normal Linux workqueue pattern, and the
		 * worker must not touch the work_struct after the callback returns.
		 * The worker's own impl->cur is the flush signal (lkpi_work_flush
		 * compares it against the work pointer without dereferencing the
		 * work); w->wk_running stays set and is reset by lkpi_queue_work()
		 * when the item is queued again.
		 */
		impl->busy = 0;
		impl->cur = NULL;
		impl->runs++;
		lkpi_wq_stats_state.runs++;
#if defined(LKPI_USERSPACE)
		/* queue_depth is maintained with the ring under the work lock. */
#else
		if (impl->mq != NULL)
			lkpi_wq_stats_state.queue_depth =
			    (uint32_t)osMessageQueueGetCount(impl->mq);
#endif
	}
}

struct workqueue_struct *lkpi_alloc_workqueue(const char *fmt, int flags,
					      int max_active)
{
	struct workqueue_struct *wq;
	struct lkpi_wq_impl *impl;
	osThreadAttr_t attr;

	(void)flags;
	(void)max_active;

	wq = kmalloc(sizeof(*wq), GFP_KERNEL);
	impl = kzalloc(sizeof(*impl), GFP_KERNEL);
	if (wq == NULL || impl == NULL) {
		kfree(wq);
		kfree(impl);
		return NULL;
	}

#if defined(LKPI_USERSPACE)
	impl->wake = osSemaphoreNew(1u, 0u, NULL);
	if (impl->wake == NULL) {
		kfree(impl);
		kfree(wq);
		return NULL;
	}
#else
	impl->mq = osMessageQueueNew(LKPI_WQ_DEPTH, sizeof(struct work_struct *),
				     NULL);
	if (impl->mq == NULL) {
		kfree(impl);
		kfree(wq);
		return NULL;
	}
#endif

	if (fmt != NULL)
		(void)snprintf(impl->name, sizeof(impl->name), "%s", fmt);
	else
		(void)snprintf(impl->name, sizeof(impl->name), "lkpi-wq");

	memset(&attr, 0, sizeof(attr));
	attr.name = impl->name;
	attr.stack_size = LKPI_WQ_STACK_SIZE;
	/* The system queue sits below the submitter (a driver callback must not
	 * starve the context that queued it); the BH queue is the one exception -
	 * a softirq outranks a task - and is created with WQ_HIGHPRI. */
	attr.priority = (flags & WQ_HIGHPRI) ? osPriorityAboveNormal
					     : osPriorityNormal;
#ifdef CONFIG_LKPI_WQ_FORCE_HIGHPRI
	/* Diagnostic arm (2026-11-14, 8821CU C5): the rate-report work sits at
	 * Normal while tcpip runs at 40; the driver purges a report that has not
	 * been handled within 500 ms.  This arm lifts every workqueue to
	 * Realtime so the C2H work can run inside that window; it is off in
	 * every delivery image. */
	attr.priority = osPriorityRealtime;
#endif
	impl->thread = osThreadNew(lkpi_worker_entry, impl, &attr);
	if (impl->thread == NULL) {
#if defined(LKPI_USERSPACE)
		(void)osSemaphoreDelete(impl->wake);
#else
		(void)osMessageQueueDelete(impl->mq);
#endif
		kfree(impl);
		kfree(wq);
		return NULL;
	}

	wq->_wq = impl;
	if (lkpi_wq_reg_n < LKPI_WQ_REG_MAX)
		lkpi_wq_reg[lkpi_wq_reg_n++] = impl;
	return wq;
}

void lkpi_destroy_workqueue(struct workqueue_struct *wq)
{
	struct lkpi_wq_impl *impl;

	if (wq == NULL)
		return;
	impl = lkpi_wq_of(wq);
	if (impl != NULL) {
		if (impl->thread != NULL)
			(void)osThreadTerminate(impl->thread);
#if defined(LKPI_USERSPACE)
		if (impl->wake != NULL)
			(void)osSemaphoreDelete(impl->wake);
#else
		if (impl->mq != NULL)
			(void)osMessageQueueDelete(impl->mq);
#endif
		kfree(impl);
	}
	kfree(wq);
}

bool lkpi_queue_work(struct workqueue_struct *wq, struct work_struct *w)
{
	struct lkpi_wq_impl *impl;
	unsigned long long state;
	int queued = 0;
#if defined(LKPI_USERSPACE)
	int wake = 0;
	int full = 0;
#endif

	if (wq == NULL || w == NULL) {
#if defined(LKPI_JOIN_TRACE)
		/* A dropped schedule_work() is silent by the interface's own
		 * contract, and it is the defect class this image was built to
		 * find: say it once per site. */
		static unsigned int said;

		if (said < 8u) {
			said++;
			lkpi_printf(ULOG_ERROR_LEVEL,
			    "lkpi: work dropped w=%p fn=%p (no queue) thread=%p\n",
			    (void *)w, w != NULL ? (void *)w->func : NULL,
			    (void *)osThreadGetId());
		}
#endif
		return false;
	}
	impl = lkpi_wq_of(wq);
	if (impl == NULL)
		return false;

	state = lkpi_spin_lock_irqsave(&lkpi_work_lock);
	if (w->wk_queued == 0) {
		w->wk_queued = 1;
		/* A queued item is not running; the worker sets this before the
		 * callback and does not clear it afterwards (the callback may
		 * free the work), so a requeue resets it here. */
		w->wk_running = 0;
		w->_wq = impl;
		queued = 1;
#if defined(LKPI_USERSPACE)
		if (impl->ring_count >= LKPI_WQ_DEPTH) {
			w->wk_queued = 0;
			queued = 0;
			full = 1;
		} else {
			impl->ring[impl->ring_tail] = w;
			impl->ring_tail =
			    (impl->ring_tail + 1u) % LKPI_WQ_DEPTH;
			impl->ring_count++;
			if (impl->worker_idle) {
				impl->worker_idle = 0;
				wake = 1;
			}
			lkpi_wq_stats_state.queue_depth = impl->ring_count;
			if (impl->ring_count >
			    lkpi_wq_stats_state.queue_max)
				lkpi_wq_stats_state.queue_max =
				    impl->ring_count;
		}
#endif
	}
	lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);

#if defined(LKPI_USERSPACE)
	if (full) {
		impl->refused++;
		lkpi_wq_stats_state.full++;
#if defined(LKPI_JOIN_TRACE)
		{
			static unsigned int said;

			if (said < 8u) {
				said++;
				lkpi_printf(ULOG_ERROR_LEVEL,
				    "lkpi: work dropped w=%p fn=%p (queue full) "
				    "thread=%p\n", (void *)w, (void *)w->func,
				    (void *)osThreadGetId());
			}
		}
#endif
		return false;
	}
	if (queued && wake)
		(void)osSemaphoreRelease(impl->wake);
	return queued != 0;
#else
	if (!queued)
		return false;

	/* The queueing itself is outside the section: a full queue with no wait is
	 * a refusal, and the flag goes back so the caller may retry. */
	if (osMessageQueuePut(impl->mq, &w, 0u, 0u) != osOK) {
		impl->refused++;
		lkpi_wq_stats_state.full++;
#if defined(LKPI_JOIN_TRACE)
		{
			static unsigned int said;

			if (said < 8u) {
				said++;
				lkpi_printf(ULOG_ERROR_LEVEL,
				    "lkpi: work dropped w=%p fn=%p (queue full) "
				    "thread=%p\n", (void *)w, (void *)w->func,
				    (void *)osThreadGetId());
			}
		}
#endif
		state = lkpi_spin_lock_irqsave(&lkpi_work_lock);
		w->wk_queued = 0;
		lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);
		return false;
	}
	{
		uint32_t depth = (uint32_t)osMessageQueueGetCount(impl->mq);

		lkpi_wq_stats_state.queue_depth = depth;
		if (depth > lkpi_wq_stats_state.queue_max)
			lkpi_wq_stats_state.queue_max = depth;
	}
	return true;
#endif
}

/*
 * The delayed work's callout: the timer only flags and queues, never runs the body -
 * the timer context may not sleep and the body may (the execution model the net80211
 * seam states for this project).
 */
static void lkpi_delayed_timer_cb(void *arg)
{
	struct delayed_work *dw = arg;
	struct lkpi_callout_shell *shell =
	    (struct lkpi_callout_shell *)(void *)dw->_callout;
	struct workqueue_struct *wq = dw->work._wq;

	shell->pending = 0;
	dw->dw_scheduled = false;

	if (wq != NULL && !dw->dw_cancel) {
		dw->work._wq = NULL;
		(void)lkpi_queue_work(wq, &dw->work);
	}
}

bool lkpi_queue_delayed_work(struct workqueue_struct *wq, struct delayed_work *dw,
			     unsigned long delay)
{
	struct lkpi_callout_shell *shell =
	    (struct lkpi_callout_shell *)(void *)dw->_callout;
	uint32_t ms;

	if (wq == NULL || dw == NULL)
		return false;

	if (!shell->inited) {
		shell->owner = dw;
		shell->timer = osTimerNew(lkpi_delayed_timer_cb, osTimerOnce, dw,
					  NULL);
		shell->inited = (shell->timer != NULL) ? 1u : 0u;
		if (!shell->inited)
			return false;
	}

	/* Re-arming an already scheduled delayed work overwrites the pending expiry,
	 * which is the interface's mod_delayed_work semantics. */
	dw->work._wq = wq;
	dw->dw_cancel = false;
	ms = (delay == 0) ? 1u : (uint32_t)jiffies_to_msecs(delay);
	shell->pending = 1;
	dw->dw_scheduled = true;
	return osTimerStart(shell->timer, ms) == osOK;
}

bool lkpi_cancel_delayed_work(struct delayed_work *dw)
{
	struct lkpi_callout_shell *shell =
	    (struct lkpi_callout_shell *)(void *)dw->_callout;
	bool was;

	if (!shell->inited)
		return false;

	was = shell->pending != 0;
	dw->dw_cancel = true;
	(void)osTimerStop(shell->timer);
	shell->pending = 0;
	dw->dw_scheduled = false;
	return was;
}

void lkpi_work_flush(struct work_struct *w)
{
	struct lkpi_wq_impl *impl;
#if defined(LKPI_JOIN_TRACE)
	uint32_t t0;
	static unsigned int said;
#endif

	if (w == NULL)
		return;
	impl = (struct lkpi_wq_impl *)w->_wq;
	/*
	 * The worker clears wk_queued before running the body and publishes
	 * impl->cur = w for the duration of the callback; it does not touch the
	 * work after the callback, because the callback may free the object that
	 * contains it.  Waiting on those two (the second only by pointer
	 * comparison) is therefore safe for the work's owner.
	 */
#if defined(LKPI_JOIN_TRACE)
	t0 = osKernelGetTickCount();
#endif
	while (w->wk_queued != 0 ||
	    (impl != NULL && impl->cur == (void *)w)) {
		(void)osDelay(1);
#if defined(LKPI_JOIN_TRACE)
		if (said < 8u &&
		    (uint32_t)(osKernelGetTickCount() - t0) >= 2000u) {
			said++;
			lkpi_printf(ULOG_ERROR_LEVEL,
			    "lkpi: flush stuck w=%p fn=%p queued=%u "
			    "running=%u thread=%p\n", (void *)w,
			    (void *)w->func, (unsigned)w->wk_queued,
			    (unsigned)(impl != NULL && impl->cur == (void *)w),
			    (void *)osThreadGetId());
			t0 = osKernelGetTickCount();
		}
#endif
	}
}

/*
 * The interface's cancel_work_sync(): if the item is still queued, mark it so
 * the worker consumes it without running the body, then wait for both the
 * queued flag and a running body.  Returns whether it was pending - the same
 * answer the interface's bool carries.
 */
bool lkpi_cancel_work_sync(struct work_struct *w)
{
	unsigned long long state;
	bool was;

	if (w == NULL)
		return false;
	state = lkpi_spin_lock_irqsave(&lkpi_work_lock);
	was = w->wk_queued != 0;
	if (was)
		w->wk_cancelled = 1;
	lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);
	/* A body that is already running is waited for, not interrupted (the
	 * interface's own contract: cancel does not stop a running callback). */
	lkpi_work_flush(w);
	return was;
}

void lkpi_flush_delayed_work(struct delayed_work *dw)
{
	(void)lkpi_cancel_delayed_work(dw);
	lkpi_work_flush(&dw->work);
}

bool lkpi_cancel_delayed_work_sync(struct delayed_work *dw)
{
	bool was = lkpi_cancel_delayed_work(dw);

	lkpi_work_flush(&dw->work);
	return was;
}

unsigned int
lkpi_wq_census(struct lkpi_wq_census *out, unsigned int max)
{
	unsigned int i;

	if (out == NULL || max == 0u)
		return 0;
	if (max > LKPI_WQ_CENSUS_MAX)
		max = LKPI_WQ_CENSUS_MAX;
	if (lkpi_wq_reg_n < max)
		max = lkpi_wq_reg_n;
	for (i = 0; i < max; i++) {
		struct lkpi_wq_impl *impl = lkpi_wq_reg[i];

		memset(&out[i], 0, sizeof(out[i]));
		if (impl == NULL)
			continue;
		(void)snprintf(out[i].name, sizeof(out[i].name), "%s",
			       impl->name);
		out[i].runs = (uint32_t)impl->runs;
		out[i].refused = (uint32_t)impl->refused;
		out[i].busy = impl->busy;
		out[i].cur = impl->cur;
#if defined(LKPI_USERSPACE)
		out[i].depth = (uint32_t)impl->ring_count;
#else
		if (impl->mq != NULL)
			out[i].depth = (uint32_t)osMessageQueueGetCount(
			    impl->mq);
#endif
		if (impl->thread != NULL) {
			out[i].stack_free =
			    (uint32_t)osThreadGetStackSpace(impl->thread);
			out[i].thread_state =
			    (uint32_t)osThreadGetState(impl->thread);
		}
	}
	return max;
}

void
lkpi_wq_stats_get(struct lkpi_wq_stats *out)
{

	if (out == NULL)
		return;
	*out = lkpi_wq_stats_state;
}

const char *
lkpi_wq_state(void)
{
	struct lkpi_wq_impl *impl;

	if (lkpi_system_wq == NULL)
		return "-";
	impl = lkpi_wq_of(lkpi_system_wq);
	if (impl == NULL || impl->thread == NULL)
		return "-";
	switch (osThreadGetState(impl->thread)) {
	case osThreadRunning:
		return "run";
	case osThreadReady:
		return "ready";
	case osThreadBlocked:
		return "block";
	case osThreadTerminated:
		return "term";
	case osThreadInactive:
		return "inactive";
	default:
		return "err";
	}
}

void *lkpi_worker_thread_id(void)
{
	if (lkpi_system_wq == NULL)
		return NULL;
	return (void *)lkpi_wq_of(lkpi_system_wq)->thread;
}

/* ------------------------------------------------------------------ */
/* the BH consumer and its nesting counter                             */
/* ------------------------------------------------------------------ */

/*
 * One BH thread consumes every tasklet (docs/HANDOFF-S0-HOST.md §4.2): the
 * dedicated `lkpi-bh` workqueue runs one callback at a time, above normal
 * priority (a softirq outranks a task), and `local_bh_disable()`'s nesting
 * counter keeps it from starting one while a section is open.  Ordinary
 * workqueue work stays on the system queue and is deliberately not gated: the
 * interface's local_bh_disable() defers softirqs, not work.
 */
static struct workqueue_struct *lkpi_bh_wq;
static volatile int lkpi_bh_depth;
static volatile int lkpi_bh_inside;
static osSemaphoreId_t lkpi_bh_unbarrier;

void
lkpi_local_bh_disable(void)
{
	(void)__atomic_add_fetch(&lkpi_bh_depth, 1, __ATOMIC_ACQ_REL);
}

void
lkpi_local_bh_enable(void)
{
	int release = 0;

	for (;;) {
		int depth = __atomic_load_n(&lkpi_bh_depth, __ATOMIC_ACQUIRE);

		if (depth == 0) {
			release = lkpi_bh_unbarrier != NULL;
			break;
		}
		if (__atomic_compare_exchange_n(&lkpi_bh_depth, &depth,
		    depth - 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
			release = (depth - 1 == 0) &&
			    (lkpi_bh_unbarrier != NULL);
			break;
		}
	}
	/* Wake the BH consumer outside the critical section: a CMSIS semaphore
	 * release may yield, and a yield inside the port's critical section is
	 * exactly the move that deadlocks the host build. */
	if (release)
		(void)osSemaphoreRelease(lkpi_bh_unbarrier);
}

extern unsigned int lkpi_napi_poll_depth;
extern unsigned int lkpi_tx_dequeue_depth;

int
lkpi_in_softirq(void)
{
	/* Tasklet/BH drain, the synchronous NAPI poll (the driver's deferred
	 * receive context), or the driver's iTXQ dequeue (the deferred transmit
	 * context).  All three are what the stack's softirq checks mean here. */
	return lkpi_bh_inside != 0 || lkpi_napi_poll_depth != 0 ||
	       lkpi_tx_dequeue_depth != 0;
}

static void
lkpi_bh_wait_open(void)
{
	/* A callback may not start while a section is open; waiting here defers
	 * every pending tasklet, which is the softirq semantics.  The 100 ms cap is
	 * only a liveness escape: a leaked count would otherwise park the BH
	 * thread silently (the interface's own failure mode), and the census
	 * counters record it. */
	while (__atomic_load_n(&lkpi_bh_depth, __ATOMIC_ACQUIRE) > 0) {
		if (lkpi_bh_unbarrier != NULL)
			(void)osSemaphoreAcquire(lkpi_bh_unbarrier, 100u);
		else
			(void)osDelay(1);
	}
}

/* ------------------------------------------------------------------ */
/* deferred callbacks (linux/interrupt.h)                              */
/* ------------------------------------------------------------------ */

/*
 * A tasklet is a coalescing BH item.  The state bit is the interface's
 * TASKLET_STATE_SCHED: it is set by the arm and cleared by the consumer, so a
 * second arm before the callback runs is one callback, and an arm made while
 * the tasklet is disabled is remembered and re-kicked by tasklet_enable().
 * The work item is the queue slot; the BH worker is the only consumer.
 */
static void lkpi_tasklet_run(struct work_struct *w)
{
	struct tasklet_struct *t = container_of(w, struct tasklet_struct, work);
	unsigned long long state;

	/* The SCHED bit stays set until the callback is actually about to run:
	 * an arm that arrives while the consumer is waiting for the BH section to
	 * open must coalesce into this same callback (the second arm would
	 * otherwise see the bit clear and queue a second run). */
	lkpi_bh_wait_open();
	if (t->count.counter > 0) {
		/* disabled while queued: the arm stays remembered; enable() kicks */
		return;
	}
	state = lkpi_spin_lock_irqsave(&lkpi_work_lock);
	t->state &= ~(1UL << TASKLET_STATE_SCHED);
	lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);
	lkpi_bh_inside = 1;
	if (t->use_callback) {
		if (t->callback != NULL)
			t->callback(t);
	} else if (t->func != NULL) {
		t->func(t->data);
	}
	lkpi_bh_inside = 0;
}

void lkpi_tasklet_schedule(struct tasklet_struct *t)
{
	unsigned long long state;
	int disabled;

	if (t == NULL)
		return;
	state = lkpi_spin_lock_irqsave(&lkpi_work_lock);
	if ((t->state & (1UL << TASKLET_STATE_SCHED)) != 0) {
		lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);
		return;
	}
	t->state |= (1UL << TASKLET_STATE_SCHED);
	disabled = t->count.counter > 0;
	lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);

	if (disabled)
		return;
	if (lkpi_bh_wq != NULL && lkpi_queue_work(lkpi_bh_wq, &t->work))
		return;
	/* no BH seam yet (init not run) or a refused slot: keep the arm and let
	 * the next arm deliver it; running it here would violate the "not in the
	 * armer's context" contract. */
	lkpi_wq_stats_state.direct++;
}

void tasklet_hi_schedule(struct tasklet_struct *t)
{
	/* One seam carries both lists; the priority split has no counterpart. */
	lkpi_tasklet_schedule(t);
}

void tasklet_init(struct tasklet_struct *t, void (*func)(unsigned long),
    unsigned long data)
{

	if (t == NULL)
		return;
	t->next = NULL;
	t->state = 0;
	t->count.counter = 0;
	t->use_callback = false;
	t->func = func;
	t->data = data;
	lkpi_work_init(&t->work, lkpi_tasklet_run);
}

void tasklet_disable(struct tasklet_struct *t)
{
	unsigned long long state;

	if (t == NULL)
		return;
	state = lkpi_spin_lock_irqsave(&lkpi_work_lock);
	t->count.counter++;
	lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);
}

void tasklet_enable(struct tasklet_struct *t)
{
	unsigned long long state;
	int kick = 0;

	if (t == NULL)
		return;
	state = lkpi_spin_lock_irqsave(&lkpi_work_lock);
	if (t->count.counter > 0)
		t->count.counter--;
	kick = (t->count.counter == 0) &&
	       ((t->state & (1UL << TASKLET_STATE_SCHED)) != 0) &&
	       (t->work.wk_queued == 0);
	lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);
	if (kick && lkpi_bh_wq != NULL)
		(void)lkpi_queue_work(lkpi_bh_wq, &t->work);
}

void tasklet_kill(struct tasklet_struct *t)
{
	unsigned long long state;

	if (t == NULL)
		return;
	state = lkpi_spin_lock_irqsave(&lkpi_work_lock);
	t->state &= ~(1UL << TASKLET_STATE_SCHED);
	if (t->work.wk_queued == 0 && t->work.wk_running == 0) {
		lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);
		return;
	}
	lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);
	/* Wait for an armed or running callback to leave the seam.  A queued item
	 * that finds itself disabled re-arms the state bit; clear it once more
	 * after the wait so kill is final. */
	lkpi_work_flush(&t->work);
	state = lkpi_spin_lock_irqsave(&lkpi_work_lock);
	t->state &= ~(1UL << TASKLET_STATE_SCHED);
	lkpi_spin_unlock_irqrestore(&lkpi_work_lock, state);
}

/* ------------------------------------------------------------------ */
/* timers                                                              */
/* ------------------------------------------------------------------ */

static struct lkpi_timer_stats lkpi_tstats;

static void lkpi_timer_cb(void *arg)
{
	struct timer_list *t = arg;

	t->tl_pending = false;
	lkpi_tstats.fires++;
	if (t->tl_func != NULL)
		t->tl_func(t);
}

void lkpi_timer_setup(struct timer_list *t, void (*func)(struct timer_list *))
{
	struct lkpi_callout_shell *shell =
	    (struct lkpi_callout_shell *)(void *)t->_callout;

	/*
	 * timer_setup is called once per timer object in Linux, but this shim's
	 * callers are not all that careful: wiphy_delayed_work_queue calls it on
	 * every queue (linuxkpi_wiphy_work.c:254).  Creating an OS timer each time
	 * would leak one CMSIS2 slot per call until the table is exhausted and
	 * every delayed work stops - which is what the rtw89 board round hit.  So
	 * the setup is idempotent for the object it is handed: an already
	 * initialised timer keeps its OS object and only takes the new callback
	 * (its pending flag is the scheduler's, not the setup's).
	 */
	if (shell->inited) {
		t->tl_func = func;
		return;
	}
	memset(t->_callout, 0, sizeof(t->_callout));
	t->tl_func = func;
	t->tl_pending = false;

	shell->owner = t;
	shell->timer = osTimerNew(lkpi_timer_cb, osTimerOnce, t, NULL);
	shell->inited = (shell->timer != NULL) ? 1u : 0u;
	lkpi_tstats.setups++;
	if (shell->timer == NULL)
		lkpi_tstats.new_fail++;
}

int lkpi_mod_timer(struct timer_list *t, unsigned long expires)
{
	struct lkpi_callout_shell *shell =
	    (struct lkpi_callout_shell *)(void *)t->_callout;
	long delta = (long)(expires - lkpi_jiffies());
	int was;

	if (!shell->inited)
		return 0;

	was = shell->pending ? 1 : 0;
	if (delta < 1)
		delta = 1;

	t->tl_pending = true;
	shell->pending = 1;
	lkpi_tstats.mods++;
	if (osTimerStart(shell->timer, (uint32_t)delta) != osOK) {
		unsigned int i;

		lkpi_tstats.mod_fail++;
		for (i = 0; i < 4u; i++) {
			if (lkpi_tstats.fail_fn[i] == (void *)t->tl_func) {
				lkpi_tstats.fail_fn_n[i]++;
				break;
			}
			if (lkpi_tstats.fail_fn[i] == NULL) {
				lkpi_tstats.fail_fn[i] = (void *)t->tl_func;
				lkpi_tstats.fail_fn_n[i] = 1;
				break;
			}
		}
		if (lkpi_tstats.mod_fail <= 4u)
			lkpi_printf(ULOG_ERROR_LEVEL,
			    "lkpi: timer arm refused fn=%p delta=%ld jiffies=%lu thread=%p\n",
			    (void *)t->tl_func, delta, lkpi_jiffies(),
			    (void *)osThreadGetId());
		t->tl_pending = false;
		shell->pending = 0;
	}
	return was;
}

int lkpi_del_timer(struct timer_list *t)
{
	struct lkpi_callout_shell *shell =
	    (struct lkpi_callout_shell *)(void *)t->_callout;
	int was;

	if (!shell->inited)
		return 0;
	was = t->tl_pending ? 1 : 0;
	(void)osTimerStop(shell->timer);
	shell->pending = 0;
	t->tl_pending = false;
	return was;
}

int lkpi_del_timer_sync(struct timer_list *t)
{
	int was = lkpi_del_timer(t);

	/* The callback clears the pending flag as its first act, so waiting for the
	 * flag is waiting for a callback that was already in flight. */
	while (t->tl_pending)
		(void)osDelay(1);
	return was;
}

int lkpi_timer_pending(const struct timer_list *t)
{
	return t->tl_pending ? 1 : 0;
}

void
lkpi_timer_stats_get(struct lkpi_timer_stats *out)
{

	if (out == NULL)
		return;
	*out = lkpi_tstats;
}

static void lkpi_timer_selftest_cb(struct timer_list *t)
{

	(void)t;
}

int
lkpi_timer_selftest(void)
{
	static struct timer_list t;
	static int armed;
	int fired;

	if (!armed) {
		timer_setup(&t, lkpi_timer_selftest_cb, 0);
		armed = 1;
	}
	(void)lkpi_mod_timer(&t, lkpi_jiffies() + 20UL);
	if (!lkpi_timer_pending(&t))
		return -1;	/* the arm itself was refused */
	(void)osDelay(120);
	fired = lkpi_timer_pending(&t) ? 0 : 1;
	return fired;
}

/* ------------------------------------------------------------------ */
/* wait queues                                                         */
/* ------------------------------------------------------------------ */

static struct lkpi_cv_shell *lkpi_wq_cv(struct wait_queue_head *wq)
{
	return (struct lkpi_cv_shell *)(void *)wq->_cv;
}

void lkpi_waitqueue_init(struct wait_queue_head *wq)
{
	struct lkpi_cv_shell *cv = lkpi_wq_cv(wq);

	memset(wq->_mtx, 0, sizeof(wq->_mtx));
	memset(wq->_cv, 0, sizeof(wq->_cv));

	lkpi_mutex_init((struct mutex *)wq->_mtx);
	/* Permits up to the number of waiters that can ever queue here; the count is
	 * bounded by the callers' structure, and a release without a waiter leaves a
	 * permit that the next wait consumes immediately - the same wake-up that
	 * arrived "early" is honoured, which is what the wait_event macros expect. */
	cv->sem = osSemaphoreNew(64u, 0u, NULL);
	cv->inited = (cv->sem != NULL) ? 1u : 0u;
}

void lkpi_waitqueue_wake(struct wait_queue_head *wq)
{
	struct lkpi_cv_shell *cv = lkpi_wq_cv(wq);
	uint32_t n = cv->waiters;

	/* Wake everyone: this queue's users re-check their condition under the lock,
	 * so a spurious wake costs one loop and never a missed one. */
	while (n-- > 0)
		(void)osSemaphoreRelease(cv->sem);
}

void lkpi_waitq_lock(struct wait_queue_head *wq)
{
	lkpi_mutex_lock((struct mutex *)wq->_mtx);
}

void lkpi_waitq_unlock(struct wait_queue_head *wq)
{
	lkpi_mutex_unlock((struct mutex *)wq->_mtx);
}

/*
 * Wait for a wake-up. Returns 1 when woken before the timeout and 0 on timeout - the
 * convention the contract header's macro comment states. The waiter count is what lets
 * a wake release exactly as many permits as there are sleepers.
 */
int lkpi_waitq_timedwait(struct wait_queue_head *wq, int ms)
{
	struct lkpi_cv_shell *cv = lkpi_wq_cv(wq);
	osStatus_t st;

	cv->waiters++;
	if (ms <= 0)
		st = osSemaphoreAcquire(cv->sem, osWaitForever);
	else
		st = osSemaphoreAcquire(cv->sem, (uint32_t)ms);
	if (cv->waiters > 0)
		cv->waiters--;

	return (st == osOK) ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* module init entries                                                 */
/* ------------------------------------------------------------------ */

/*
 * The interface's module_init() lands each entry point in the .lkpi_init
 * section; this is the walker that runs them, in section order, once. The
 * section is bracketed by its own two symbols and kept apart from .lkpi_module
 * (the usb_driver registry, whose walk is lkpi_usb_init()), so the two walks
 * cannot disturb each other's byte layout. The bracket symbols are weak for the
 * same reason the module walker's are: a build that carries no entries says so
 * instead of failing to link.
 */
extern lkpi_init_fn_t __lkpi_init_start[] __attribute__((weak));
extern lkpi_init_fn_t __lkpi_init_end[] __attribute__((weak));

void lkpi_module_init_run(void)
{
	static bool walked;
	lkpi_init_fn_t *it;
	unsigned int n = 0;

	if (walked)
		return;
	walked = true;

	if (__lkpi_init_start == NULL || __lkpi_init_end == NULL ||
	    (uintptr_t)__lkpi_init_end <= (uintptr_t)__lkpi_init_start) {
		lkpi_printf(ULOG_INFO_LEVEL,
		    "lkpi: no .lkpi_init entries in this link\n");
		return;
	}
	for (it = __lkpi_init_start; it < __lkpi_init_end; it++) {
		if (*it == NULL)
			continue;
		(void)(*it)();
		n++;
	}
	lkpi_printf(ULOG_INFO_LEVEL, "lkpi: %u module init entr%s run\n", n,
	    n == 1u ? "y" : "ies");
}

/* ------------------------------------------------------------------ */
/* the calling thread's task object                                    */
/* ------------------------------------------------------------------ */

/*
 * The interface resolves `current` to the running task's record. On this port a
 * task IS a thread, so the body hands back one stable object per thread, keyed
 * on the identity the kernel gave it. The table is fixed and small, and a
 * thread that arrives when it is full is counted and refused - a NULL, never a
 * shared object: two threads sharing one identity would look alike to every
 * caller that compares `current`, and a driver's own "am I the interrupt
 * thread?" test compares exactly that. The table is sized for the images this
 * repository builds; an overflow is a bring-up bug and prints once.
 */
#define	LKPI_TASK_SLOTS		16

struct lkpi_task_slot {
	osThreadId_t		id;
	struct task_struct	task;
};

static struct lkpi_task_slot lkpi_task_slots[LKPI_TASK_SLOTS];
static unsigned int lkpi_task_count;
static unsigned int lkpi_task_overflow;

/*
 * The thread name is a nicety of the task record, and a minimal CMSIS backend
 * (the ones some host suites link) does not carry it. The reference is weak for
 * exactly that reason: a backend without the call leaves comm empty instead of
 * failing the link, and every other field of the record is still the port's own.
 */
extern const char *osThreadGetName(osThreadId_t thread_id) __attribute__((weak));

struct task_struct *lkpi_current(void)
{
	osThreadId_t id = osThreadGetId();
	unsigned int i;

	if (id == NULL)
		return NULL;
	for (i = 0; i < LKPI_TASK_SLOTS; i++) {
		if (lkpi_task_slots[i].id == id)
			return &lkpi_task_slots[i].task;
	}
	if (lkpi_task_count >= LKPI_TASK_SLOTS) {
		lkpi_task_overflow++;
		if (lkpi_task_overflow == 1u)
			lkpi_printf(ULOG_ERROR_LEVEL,
			    "lkpi: task identity table full (%u slots); a thread that "
			    "needs current must get a slot\n",
			    (unsigned int)LKPI_TASK_SLOTS);
		return NULL;
	}
	i = lkpi_task_count++;
	lkpi_task_slots[i].id = id;
	(void)memset(&lkpi_task_slots[i].task, 0, sizeof(lkpi_task_slots[i].task));
	lkpi_task_slots[i].task.pid = (pid_t)(i + 1u);
	if (osThreadGetName != NULL) {
		const char *name = osThreadGetName(id);

		if (name != NULL)
			(void)snprintf(lkpi_task_slots[i].task.comm,
			    sizeof(lkpi_task_slots[i].task.comm), "%s", name);
	}
	return &lkpi_task_slots[i].task;
}

/* ------------------------------------------------------------------ */
/* start-up                                                            */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* RCU grace periods and deferred release                              */
/* ------------------------------------------------------------------ */

struct lkpi_rcu_deferred {
	void		*ptr;
	struct rcu_head	*head;
	void		(*func)(struct rcu_head *head);
};

#define	LKPI_RCU_DEFERRED_MAX	64u

static int lkpi_rcu_readers;
static struct lkpi_rcu_deferred lkpi_rcu_deferred[LKPI_RCU_DEFERRED_MAX];
static volatile unsigned int lkpi_rcu_deferred_n;
static struct work_struct lkpi_rcu_reclaim_work;
static volatile unsigned int lkpi_rcu_overflow;
static spinlock_t lkpi_rcu_lock;

void
lkpi_rcu_read_lock(void)
{
	(void)__atomic_add_fetch(&lkpi_rcu_readers, 1, __ATOMIC_ACQ_REL);
}

void
lkpi_rcu_read_unlock(void)
{
	for (;;) {
		int readers = __atomic_load_n(&lkpi_rcu_readers,
		    __ATOMIC_ACQUIRE);

		if (readers <= 0)
			return;
		if (__atomic_compare_exchange_n(&lkpi_rcu_readers, &readers,
		    readers - 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
			return;
	}
}

/*
 * The grace period on this port: wait until no reader is active.  A reader
 * that is preempted inside its section keeps the count up, which is exactly
 * the hazard the old empty implementation missed.  Polling with a 1 ms yield
 * is deliberate - the interface allows synchronize_rcu() to sleep, and a
 * blocking wait needs a wake path the counter does not have yet; the cost is
 * bounded by the length of the read sections (the K2 experiment records it).
 */
void
lkpi_synchronize_rcu(void)
{
	while (__atomic_load_n(&lkpi_rcu_readers, __ATOMIC_ACQUIRE) > 0)
		(void)osDelay(1);
}

static void
lkpi_rcu_reclaim(struct work_struct *w)
{
	(void)w;
	lkpi_synchronize_rcu();
	for (;;) {
		struct lkpi_rcu_deferred d;
		unsigned long long state =
		    lkpi_spin_lock_irqsave(&lkpi_rcu_lock);

		if (lkpi_rcu_deferred_n == 0) {
			lkpi_spin_unlock_irqrestore(&lkpi_rcu_lock, state);
			return;
		}
		lkpi_rcu_deferred_n--;
		d = lkpi_rcu_deferred[lkpi_rcu_deferred_n];
		lkpi_spin_unlock_irqrestore(&lkpi_rcu_lock, state);

		if (d.head != NULL) {
			if (d.func != NULL)
				d.func(d.head);
		} else {
			kfree(d.ptr);
		}
	}
}

static void
lkpi_rcu_enqueue(void *ptr, struct rcu_head *head,
    void (*func)(struct rcu_head *head))
{
	unsigned long long state = lkpi_spin_lock_irqsave(&lkpi_rcu_lock);

	if (lkpi_rcu_deferred_n < LKPI_RCU_DEFERRED_MAX) {
		struct lkpi_rcu_deferred *d = &lkpi_rcu_deferred[lkpi_rcu_deferred_n];

		d->ptr = ptr;
		d->head = head;
		d->func = func;
		lkpi_rcu_deferred_n++;
		lkpi_spin_unlock_irqrestore(&lkpi_rcu_lock, state);
		(void)lkpi_queue_work(lkpi_bh_wq != NULL ? lkpi_bh_wq : lkpi_system_wq,
				      &lkpi_rcu_reclaim_work);
		return;
	}
	lkpi_spin_unlock_irqrestore(&lkpi_rcu_lock, state);
	/* The bounded list is full: release now rather than leak, and count it -
	 * a non-zero overflow means the reclaim pass is not keeping up. */
	(void)__atomic_add_fetch(&lkpi_rcu_overflow, 1u, __ATOMIC_RELAXED);
	if (head != NULL) {
		if (func != NULL)
			func(head);
	} else {
		kfree(ptr);
	}
}

void
lkpi_kfree_rcu_defer(void *ptr)
{
	if (ptr != NULL)
		lkpi_rcu_enqueue(ptr, NULL, NULL);
}

void
lkpi_call_rcu(struct rcu_head *head, void (*func)(struct rcu_head *head))
{
	if (head != NULL)
		lkpi_rcu_enqueue(NULL, head, func);
}

void
lkpi_rcu_barrier(void)
{
	lkpi_synchronize_rcu();
	lkpi_rcu_reclaim(NULL);
}


/*
 * The FreeBSD platform has no FreeRTOS tick hook, so nothing advanced the
 * interface's jiffies: scans, MLME timers and connect timeouts all ran on a
 * clock frozen at zero (the RX-slot trace printed tick 0).  The kernel's hz
 * is 1000 here, so a one-tick callout is one millisecond and matches HZ.
 *
 * This is the FreeBSD port's platform contract; the RTOS boards advance
 * jiffies from their tick hook (freertos_hooks.c), so the callout and the
 * FreeBSD-only headers stay inside this guard.
 */
/*
 * A FreeBSD *userland* build also defines __FreeBSD__, but it has no kernel
 * callout API and its host platform owns the tick.  LKPI_USERSPACE is the
 * explicit marker for that environment; the RTOS images and a FreeBSD kernel
 * build do not define it.
 */
#if defined(__FreeBSD__) && !defined(LKPI_USERSPACE)
static struct callout lkpi_jiffies_co;

static void
lkpi_jiffies_tick(void *arg)
{
	(void)arg;
	lkpi_tick_advance();
	callout_reset(&lkpi_jiffies_co, 1, lkpi_jiffies_tick, NULL);
}

static void
lkpi_jiffies_uninit(void *arg)
{
	(void)arg;
	callout_drain(&lkpi_jiffies_co);
}

SYSUNINIT(lkpi_jiffies_uninit, SI_SUB_DRIVERS, SI_ORDER_ANY,
    lkpi_jiffies_uninit, NULL);
#endif /* __FreeBSD__ && !LKPI_USERSPACE */

void lkpi_core_init(void)
{
	if (lkpi_system_wq != NULL)
		return;

	lkpi_system_wq = lkpi_alloc_workqueue("lkpi-system", 0, 1);
	if (lkpi_system_wq == NULL)
		lkpi_fatal("the system workqueue could not be created");

	lkpi_bh_wq = lkpi_alloc_workqueue("lkpi-bh", WQ_HIGHPRI, 1);
	if (lkpi_bh_wq == NULL)
		lkpi_fatal("the BH workqueue could not be created");
	lkpi_bh_unbarrier = osSemaphoreNew(8u, 0u, NULL);
	lkpi_work_init(&lkpi_rcu_reclaim_work, lkpi_rcu_reclaim);

#if defined(__FreeBSD__) && !defined(LKPI_USERSPACE)
	callout_init(&lkpi_jiffies_co, 1);
	callout_reset(&lkpi_jiffies_co, 1, lkpi_jiffies_tick, NULL);
#endif
}
