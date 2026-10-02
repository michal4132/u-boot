/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "rk3026-isolation.h"
#include "rk3026-guards.h"
/* Source-independent containment. Do not inspect DDR before resetting it or
 * touch the ROM's USB transport. Cache checks are safety prerequisites,
 * not a fingerprint of the boot path or the retained DDR configuration.
 */

static int match(const struct rk3026_ddr_io *io, const u8 *pairs,
		 u32 count)
{
	for (u32 i = 0; i < count; ++i) {
		const struct rk3026_guard *g = &rk3026_guards[pairs[i]];
		if (io->read(io->context, g->address) != g->value)
			return 0;
	}
	return 1;
}

static int reset_wait(const struct rk3026_ddr_io *io, u32 address, u32 value)
{
	io->write(io->context, address, (value << 16) | value);
	for (u32 i = 1; i <= io->poll_limit; ++i) {
		io->delay_us(io->context, 1);
		if ((io->read(io->context, address) & value) == value)
			return 1;
	}
	return 0;
}

static int cache(const struct rk3026_ddr_io *io)
{
	/* Require the supported inactive cache/coherency state. */
	static const u8 pairs[] = {
		RK_G_10138000_4100C0C9, RK_G_10138004_9E100100, RK_G_10138100_0,
		RK_G_10138104_2020000, RK_G_10138730_0, RK_G_1013877C_0,
		RK_G_101387BC_0, RK_G_101387FC_0, RK_G_10138F60_0,
		RK_G_1013C000_0, RK_G_1013C004_501, RK_G_1013C008_3030000,
		RK_G_10138F80_0,
	};
	return match(io, pairs, sizeof(pairs));
}

int rk3026_boot_isolate(const struct rk3026_ddr_io *io)
{
	u32 core_reset, dma_reset, idle_request, idle_status;

	if (!io || !io->read || !io->write || !io->delay_us ||
	    !io->poll_limit || io->poll_limit > 1000)
		return RK3026_ISOLATION_BAD_IO;
	/* Assert master resets unconditionally. Do not read PL330 while an
	 * earlier initialization may already have left it held in reset.
	 */
	if (!reset_wait(io, 0x20000110, 0x10))
		return RK3026_ISOLATION_CPU_RESET;
	if (!reset_wait(io, 0x20000120, 1))
		return RK3026_ISOLATION_DMA_RESET;
	io->delay_us(io->context, 100);
	core_reset = io->read(io->context, 0x20000110);
	dma_reset = io->read(io->context, 0x20000120);
	if (!(core_reset & 0x10) || !(dma_reset & 1) || !cache(io))
		return RK3026_ISOLATION_CACHE;
	io->write(io->context, 0x20008148, 0x1e001e00);
	for (u32 i = 1; i <= io->poll_limit; ++i) {
		io->delay_us(io->context, 1);
		idle_request = io->read(io->context, 0x20008148);
		idle_status = io->read(io->context, 0x2000814c);
		if ((idle_request & 0x1e00) != 0x1e00)
			return RK3026_ISOLATION_IDLE;
		if ((idle_status & 0x079e0000) == 0x079e0000)
			break;
		if (i == io->poll_limit)
			return RK3026_ISOLATION_IDLE;
	}
	io->delay_us(io->context, 100);
	core_reset = io->read(io->context, 0x20000110);
	dma_reset = io->read(io->context, 0x20000120);
	if (!(core_reset & 0x10) || !(dma_reset & 1) || !cache(io))
		return RK3026_ISOLATION_CACHE;
	idle_request = io->read(io->context, 0x20008148);
	idle_status = io->read(io->context, 0x2000814c);
	if ((idle_request & 0x1e00) != 0x1e00 || (idle_status & 0x079e0000) != 0x079e0000)
		return RK3026_ISOLATION_IDLE;
	return RK3026_ISOLATION_OK;
}
