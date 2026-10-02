/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "rk3026-boot-ddr.h"
#include <asm/arch-rockchip/boot_mode.h>

/* Entry/recovery policy only. Clock and DDR initialization must not depend on
 * a retained register fingerprint or on which transport called SPL.
 */
#define OS0 0x200081c8u

static int snapshot(const struct rk3026_ddr_io *io, const u32 expected[8])
{
	u32 mismatch = 0;

	for (u32 i = 0; i < 8; ++i) {
		mismatch |= io->read(io->context, OS0 + 4 * i) ^ expected[i];
	}
	return mismatch != 0;
}

int rk3026_boot_metadata(const struct rk3026_ddr_io *io,
			const u32 original[8])
{
	u32 expected[8];

	for (u32 i = 0; i < 8; ++i)
		expected[i] = original[i];

#ifdef CONFIG_ROCKCHIP_RK3026_SPL_NAND
	/* Honor an explicit download request across every ROM NAND candidate,
	 * including a reset before geometry publication. Keep the request until
	 * the USB-loaded stage reaches U-Boot's common boot-mode handler.
	 */
	if (original[4] == BOOT_BROM_DOWNLOAD)
		return snapshot(io, expected) ? RK3026_BOOT_CONTEXT : RK3026_BOOT_DOWNLOAD;
#endif

	/* Reinitialize owned DDR metadata regardless of the previous boot.
	 * Boot modes select special actions, never permission to initialize RAM.
	 * Preserve the mode for U-Boot proper; publish geometry only after DDR
	 * training and the RAM sanity check have succeeded.
	 */
	if (snapshot(io, expected))
		return RK3026_METADATA_SCRATCH;
	expected[2] &= ~0xffu;
	io->write(io->context, OS0 + 8, expected[2]);
	if (snapshot(io, expected))
		return RK3026_METADATA_READBACK;
	expected[1] = 0x6000;
	io->write(io->context, OS0 + 4, expected[1]);
	if (snapshot(io, expected))
		return RK3026_METADATA_READBACK;
	return RK3026_METADATA_OK;
}
