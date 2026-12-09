/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Newlib's <sys/types.h> (pulled by the BSP libusb header) defines
 * clockid_t as unsigned long, while the KPI core defines it as int (the
 * Linux contract). Both typedefs cannot coexist under one name, and only
 * the KPI's own timekeeping inlines use it. Rename the KPI spelling while
 * its header is parsed, then let newlib own the public name.
 */
#ifndef LKPI_USB_CLOCKID_H
#define LKPI_USB_CLOCKID_H

#define clockid_t lkpi_clockid_t
#include "linuxkpi_core.h"
#undef clockid_t

#include "libusb.h"

#endif /* LKPI_USB_CLOCKID_H */
