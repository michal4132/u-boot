/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef RK3026_BOOT_DDR_H
#define RK3026_BOOT_DDR_H
#include "rk3026-metadata.h"
#include "rk3026-isolation.h"

enum rk3026_boot_result {
	RK3026_BOOT_DOWNLOAD = 1, /* Intentional NAND skip, not an init failure. */
	RK3026_BOOT_CONTEXT = -90,
	RK3026_BOOT_RAM = -91,
	RK3026_BOOT_RELEASE = -92,
};

/* SRAM CPU0, caches/MMU off, IRQ/FIQ masked, inherited watchdog stopped and
 * original scratch captured before installing the MaskROM recovery pair.
 * A zero result means bounded DDR preparation, small RAM sanity check and bus
 * release completed. This is not a full memory test. A failure must halt;
 * USB BootROM does not interpret the returned status.
 */
int rk3026_boot_ddr(const struct rk3026_ddr_io *io, const u32 original[8]);
#endif
