/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * fake_gtimer.c - host-test implementation of the image's clock seam
 * (lkpi_port_now_ticks / lkpi_port_ticks_per_sec, declared in
 * ports/libusb/lkpi_usb_libusb.h).
 *
 * On the board the seam reads the AArch64 virtual counter (24 MHz). Here it
 * reads CLOCK_MONOTONIC and reports one microsecond per tick, so the backend's
 * tick-to-microsecond arithmetic is exact and the host test can assert that the
 * age histogram was populated.
 */

#include <stdint.h>
#include <time.h>

#include "lkpi_usb_libusb.h"

uint64_t
lkpi_port_now_ticks(void)
{
	struct timespec ts;

	(void)clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

uint32_t
lkpi_port_ticks_per_sec(void)
{
	return 1000000u;
}
