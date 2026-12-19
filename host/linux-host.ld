/* SPDX-License-Identifier: BSD-3-Clause
 *
 * Linker fragments for the Linux userspace port.
 *
 * The LinuxKPI uses the kernel's section-walk convention for module init
 * entries and USB driver records.  A normal ELF link has no such anchors, so
 * keep the two sections and point the symbols the walkers declare at their
 * boundaries.  INSERT AFTER keeps the host's own startup/dynamic sections from
 * the system linker script.
 */
SECTIONS
{
	.lkpi_module : ALIGN(8) {
		__lkpi_module_start = .;
		KEEP(*(.lkpi_module))
		__lkpi_module_end = .;
	}

	.lkpi_init : ALIGN(8) {
		__lkpi_init_start = .;
		KEEP(*(.lkpi_init))
		__lkpi_init_end = .;
	}
}
INSERT AFTER .data;
