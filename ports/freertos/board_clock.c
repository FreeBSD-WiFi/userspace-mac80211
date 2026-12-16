/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * @file    board_clock.c
 * @brief   The image's monotonic tick source, for the port-side measurements
 *          that need a resolution finer than the kernel tick.
 *
 * The libusb backend ages one transfer from submit to completion; the 1 kHz
 * kernel tick cannot resolve that (a bulk transfer is tens of microseconds to
 * a few milliseconds), so the backend takes its timestamps through the seam
 * declared in lkpi_usb_libusb.h and this file supplies it from the board's
 * architectural counter. The counter is the AArch64 virtual counter
 * (cntvct_el0, CNTFRQ on this board: 24 MHz) - the same time base the FreeRTOS
 * tick uses, read through the BSP's only register face (generic_timer.h), never
 * by poking the register here.
 *
 * The numbers are observations: nothing in the data path branches on them.
 */

#include <stdint.h>

#include "generic_timer.h"
/* The two symbols below are consumed by whichever bus backend is linked; their
 * prototypes live in that backend's header.  This translation unit itself only
 * reads the BSP timer, so it deliberately does not include a USB backend header
 * (the 8189 SDIO line links neither USB backend). */

uint64_t
lkpi_port_now_ticks(void)
{
	return gtimer_count_get();
}

uint32_t
lkpi_port_ticks_per_sec(void)
{
	return gtimer_freq_get();
}
