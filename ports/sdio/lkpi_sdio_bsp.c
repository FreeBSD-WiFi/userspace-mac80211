/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * lkpi_sdio_bsp - the linuxkpi SDIO seam over the BSP's generic SDIO API.
 *
 * The linuxkpi SDIO engine (linuxkpi/bus/sdio.c) is the adapter-neutral core:
 * it owns the Linux SDIO semantics (claim, function power-up sequence, the
 * transfer splitter, block-size bookkeeping, the interrupt pump and the
 * driver registry) and reaches the card only through the narrow seam in
 * lkpi_sdio_backend.h.  This file is the adapter side of that seam on the
 * RK3568 board: every seam operation becomes one call into the BSP's generic
 * SDIO host interface, declared in <sdio/sdio_host.h>.  The BSP owns the
 * controller, the card stack and the host's transfer-length discipline
 * (chunking, alignment and staging); nothing of that leaks through here.
 *
 * The seam's error family is deliberately the same numbering as the BSP
 * interface's (both mirror the imported SDIO stack's status family, by the
 * constants in sdio_host.h and lkpi_sdio_backend.h), so the BSP's return
 * values are passed through unchanged rather than relabelled.
 *
 * Card interrupts: the seam installs the BSP's card-interrupt callback during
 * card_init; the callback runs in interrupt context and its entire contract is
 * to wake the engine's pump through lkpi_sdio_pump_notify().  The engine reads
 * the card's pending word and runs the driver's handler on the pump thread
 * under the bus claim.  card_irq_mode() switches the BSP's card-interrupt line
 * on or off and passes its return value through, so a host without a
 * card-interrupt path reports -LKPI_SDIO_BE_ERR_HOST to the engine's
 * lkpi_sdio_pump_irq_set() exactly as the seam promises.
 *
 * No fsl_sdmmc header or type is included here: the BSP library is the only
 * owner of the SDIO stack below the generic interface.
 */

#include "lkpi_sdio_bsp.h"

#include <sdio/sdio_host.h>

#include "lkpi_sdio_backend.h"
#include "linuxkpi_sdio.h"

#include <string.h>

_Static_assert(SDIO_HOST_MAX_FUNCS == LKPI_SDIO_BE_MAX_FUNCS,
    "the BSP SDIO interface and the linuxkpi SDIO seam must agree on the function count");

/*
 * One host, one card: the engine is single-card and the board wires only
 * host index 0.  The context publishes the handle sdio_host_get(0) returned
 * only once card_init has succeeded; it is NULL before that and after
 * card_deinit, so every other entry refuses with -NOCARD until a card is up.
 */
struct lkpi_sdio_bsp_ctx {
	struct sdio_host	*host;
};

static struct lkpi_sdio_bsp_ctx lkpi_sdio_bsp_ctx;

/*
 * The card-interrupt upcall: interrupt context, only wakes the pump.  The
 * engine's pump thread reads the pending word under the claim and dispatches
 * the driver's handler; the engine re-arms the line after each pump cycle.
 */
static void
lkpi_sdio_bsp_card_irq(void *arg)
{

	(void)arg;

	lkpi_sdio_pump_notify();
}

/* --- card bring-up and teardown ------------------------------------------- */

static int
lkpi_sdio_bsp_card_init(void *ctx, struct lkpi_sdio_be_card_info *info)
{
	struct lkpi_sdio_bsp_ctx *c = ctx;
	struct sdio_host_card_info host_info;
	struct sdio_host *host;
	unsigned int i;
	int st;

	if (c == NULL || info == NULL)
		return -LKPI_SDIO_BE_ERR_INVAL;

	(void)memset(info, 0, sizeof(*info));
	(void)memset(&host_info, 0, sizeof(host_info));

	host = sdio_host_get(0u);
	if (host == NULL) {
		lkpi_printf(ULOG_ERROR_LEVEL,
		    "sdiobsp: the board wires no SDIO host 0\n");
		return -LKPI_SDIO_BE_ERR_NOCARD;
	}

	/* Wire the card's interrupt upcall before the card comes up, as the
	 * BSP interface's bring-up order asks; the line itself stays off until
	 * the engine turns it on through card_irq_mode(). */
	st = sdio_host_irq_set_callback(host, lkpi_sdio_bsp_card_irq, c);
	if (st != 0) {
		lkpi_printf(ULOG_ERROR_LEVEL,
		    "sdiobsp: card-interrupt callback install failed (%d)\n", st);
		return st;
	}

	st = sdio_host_card_init(host, &host_info);
	if (st != 0) {
		lkpi_printf(ULOG_ERROR_LEVEL,
		    "sdiobsp: card bring-up failed (%d)\n", st);
		return st;
	}

	/* Publish the host only now: a failed bring-up leaves the seam with no
	 * card, as the BSP interface's contract asks ("no other call may be
	 * made until a later successful card_init"). */
	c->host = host;

	/* Identity and geometry only; the engine's function layer reads this
	 * record and keeps the register image itself. */
	info->vendor = host_info.vendor;
	info->device = host_info.device;
	info->fn0_max_block = host_info.fn0_max_block;
	for (i = 0u; i < (unsigned int)LKPI_SDIO_BE_MAX_FUNCS; i++)
		info->fn_max_block[i] = host_info.fn_max_block[i];
	info->func_count = host_info.func_count;
	info->cccr_version = host_info.cccr_version;
	info->sdio_version = host_info.sdio_version;
	info->ocr = host_info.ocr;
	info->clock_hz = host_info.clock_hz;
	info->host_max_blk_size = host_info.host_max_blk_size;
	info->host_max_blk_count = host_info.host_max_blk_count;
	info->host_max_req_size = host_info.host_max_req_size;
	info->bus_width = host_info.bus_width;
	info->memory_present = host_info.memory_present;
	info->high_speed = host_info.high_speed;
	info->multi_block = host_info.multi_block;

	return 0;
}

static void
lkpi_sdio_bsp_card_deinit(void *ctx)
{
	struct lkpi_sdio_bsp_ctx *c = ctx;

	if (c == NULL || c->host == NULL)
		return;

	/* Mask the card's interrupt line before tearing the card down so the
	 * upcall cannot run against a card that is going away.  A host with no
	 * card-interrupt path reports an error here, which is harmless during
	 * teardown. */
	(void)sdio_host_irq_mode(c->host, false);
	sdio_host_card_deinit(c->host);
	c->host = NULL;
}

/* --- transfers ------------------------------------------------------------ */

static int
lkpi_sdio_bsp_io_direct(void *ctx, unsigned int func, unsigned int addr,
    bool write, u8 *value)
{
	struct lkpi_sdio_bsp_ctx *c = ctx;

	if (c == NULL || c->host == NULL)
		return -LKPI_SDIO_BE_ERR_NOCARD;
	if (value == NULL || func > (unsigned int)LKPI_SDIO_BE_MAX_FUNCS)
		return -LKPI_SDIO_BE_ERR_INVAL;

	return sdio_host_io_direct(c->host, func, addr, write, value);
}

static int
lkpi_sdio_bsp_io_extended(void *ctx, unsigned int func, unsigned int addr,
    void *buf, unsigned int count, unsigned int flags)
{
	struct lkpi_sdio_bsp_ctx *c = ctx;
	unsigned int host_flags = 0u;

	if (c == NULL || c->host == NULL)
		return -LKPI_SDIO_BE_ERR_NOCARD;
	if (buf == NULL || count == 0u ||
	    func > (unsigned int)LKPI_SDIO_BE_MAX_FUNCS)
		return -LKPI_SDIO_BE_ERR_INVAL;

	/* Spell the three flags out rather than forwarding the raw word: the
	 * numeric values happen to match today, and the mapping keeps its
	 * meaning if either side ever renumbers.  The byte/block split, count
	 * handling and host limits stay the BSP's business. */
	if ((flags & LKPI_SDIO_BE_F_WRITE) != 0u)
		host_flags |= SDIO_HOST_F_WRITE;
	if ((flags & LKPI_SDIO_BE_F_BLOCK) != 0u)
		host_flags |= SDIO_HOST_F_BLOCK;
	if ((flags & LKPI_SDIO_BE_F_INCR) != 0u)
		host_flags |= SDIO_HOST_F_INCR;

	return sdio_host_io_extended(c->host, func, addr, buf, count,
	    host_flags);
}

static int
lkpi_sdio_bsp_set_block_size(void *ctx, unsigned int func, unsigned int size)
{
	struct lkpi_sdio_bsp_ctx *c = ctx;

	if (c == NULL || c->host == NULL)
		return -LKPI_SDIO_BE_ERR_NOCARD;
	if (func > (unsigned int)LKPI_SDIO_BE_MAX_FUNCS)
		return -LKPI_SDIO_BE_ERR_INVAL;

	return sdio_host_set_block_size(c->host, func, size);
}

/* --- interrupts ----------------------------------------------------------- */

static int
lkpi_sdio_bsp_irq_pending(void *ctx, u8 *pending)
{
	struct lkpi_sdio_bsp_ctx *c = ctx;

	if (c == NULL || c->host == NULL)
		return -LKPI_SDIO_BE_ERR_NOCARD;
	if (pending == NULL)
		return -LKPI_SDIO_BE_ERR_INVAL;

	return sdio_host_irq_pending(c->host, pending);
}

static int
lkpi_sdio_bsp_card_irq_mode(void *ctx, unsigned int enable)
{
	struct lkpi_sdio_bsp_ctx *c = ctx;

	if (c == NULL || c->host == NULL)
		return -LKPI_SDIO_BE_ERR_NOCARD;

	return sdio_host_irq_mode(c->host, enable != 0u);
}

/* --- installation --------------------------------------------------------- */

static const struct lkpi_sdio_be_ops lkpi_sdio_bsp_ops = {
	.card_init = lkpi_sdio_bsp_card_init,
	.card_deinit = lkpi_sdio_bsp_card_deinit,
	.io_direct = lkpi_sdio_bsp_io_direct,
	.io_extended = lkpi_sdio_bsp_io_extended,
	.set_block_size = lkpi_sdio_bsp_set_block_size,
	.irq_pending = lkpi_sdio_bsp_irq_pending,
	.card_irq_mode = lkpi_sdio_bsp_card_irq_mode,
};

void
lkpi_sdio_bsp_install(void)
{

	lkpi_sdio_be_register(&lkpi_sdio_bsp_ops, &lkpi_sdio_bsp_ctx);
}
