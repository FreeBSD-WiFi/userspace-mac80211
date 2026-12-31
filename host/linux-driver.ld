/* SPDX-License-Identifier: BSD-3-Clause
 *
 * Linker fragments for a driver shared object.
 *
 * Driver sources still use the kernel module_init() and module_usb_driver()
 * macros, so their entries live in .lkpi_init and .lkpi_module.  These
 * sections are private to each driver object, so give them their own anchor
 * names rather than the names the host executable uses for its built-in
 * entries.  The driver module glue walks these anchors when dlopen loads it.
 */
SECTIONS
{
	.lkpi_module : ALIGN(8) {
		__lw_driver_module_start = .;
		KEEP(*(.lkpi_module))
		__lw_driver_module_end = .;
	}

	.lkpi_init : ALIGN(8) {
		__lw_driver_init_start = .;
		KEEP(*(.lkpi_init))
		__lw_driver_init_end = .;
	}
}
INSERT AFTER .data;
