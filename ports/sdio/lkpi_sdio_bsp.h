/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * lkpi_sdio_bsp.h - entry point of the RTOS SDIO backend over the BSP's
 * generic SDIO host interface.
 *
 * The backend itself lives in lkpi_sdio_bsp.c and maps the linuxkpi SDIO
 * seam (linuxkpi/include/linux80211/lkpi_sdio_backend.h) onto the BSP's
 * <sdio/sdio_host.h>.  An image installs it once, before lkpi_sdio_start().
 */

#ifndef LKPI_SDIO_BSP_H
#define LKPI_SDIO_BSP_H

/* Install the BSP-backed SDIO backend on the linuxkpi SDIO seam.  Call once
 * before lkpi_sdio_start(); the card itself is brought up by the engine's
 * start through the seam's card_init. */
void	lkpi_sdio_bsp_install(void);

#endif /* LKPI_SDIO_BSP_H */
