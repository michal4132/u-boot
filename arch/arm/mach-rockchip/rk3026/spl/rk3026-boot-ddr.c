/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "rk3026-boot-ddr.h"
#include "rk3026-guards.h"

static int context(const struct rk3026_ddr_io *io, const u32 original[8],
		   u32 geometry, int prepared, int released)
{
	static const u8 guards[] = {
		RK_G_10138000_4100C0C9, RK_G_10138004_9E100100,
		RK_G_10138100_0, RK_G_10138104_2020000, RK_G_10138730_0,
		RK_G_1013877C_0, RK_G_101387BC_0, RK_G_101387FC_0,
		RK_G_10138F60_0, RK_G_1013C000_0, RK_G_1013C004_501,
		RK_G_1013C008_3030000, RK_G_10138F80_0,
	};
	for (u32 i = 0; i < sizeof(guards); ++i) {
		const struct rk3026_guard *g = &rk3026_guards[guards[i]];
		if (io->read(io->context, g->address) != g->value)
			return 0;
	}
	for (u32 i = 0; i < 8; ++i) {
		u32 expected = original[i];
		if (i == 1) expected = geometry;
		if (i == 2) expected &= ~0xffu;
		if (io->read(io->context, 0x200081c8 + 4*i) != expected)
			return 0;
	}
	if (!(io->read(io->context, 0x20000110) & 0x10) ||
	    !(io->read(io->context, 0x20000120) & 1) ||
	    (io->read(io->context, 0x20008148) & 0x1e00) != (released ? 0u : 0x1e00u) ||
	    (io->read(io->context, 0x2000814c) & 0x079e0000) != (released ? 0u : 0x079e0000u))
		return 0;
	/* Do not access controller/PHY until clocks, reset and isolation agree. */
	return !prepared || (!(io->read(io->context, 0x20000124) & 0x0f00) &&
		!(io->read(io->context, 0x200000ac) & 0x0103) &&
		!(io->read(io->context, 0x200000d0) & 0x002c) &&
		!(io->read(io->context, 0x200000e4) & 0x0090) &&
		(io->read(io->context, 0x20000040) & 0x1011) == 0x1011 &&
		io->read(io->context, 0x20000010) == 0x304b &&
		io->read(io->context, 0x20000014) == 0x1441 &&
		(io->read(io->context, 0x20004008) & 7) == 3 &&
		(io->read(io->context, 0x20004048) & 1) &&
		!(io->read(io->context, 0x20004040) & 0x80000000u) &&
		io->read(io->context, 0x200040d0) == 78 &&
		!(io->read(io->context, 0x2000a008) & 3));
}

int rk3026_boot_ddr(const struct rk3026_ddr_io *io, const u32 original[8])
{
	if (!io || !io->read || !io->write || !io->delay_us || !original ||
	    !io->poll_limit || io->poll_limit > 1000)
		return RK3026_DDR_BAD_IO;
	u32 geometry = 0x6000;
	int ret = rk3026_boot_metadata(io, original);
	if (ret) return ret;
	ret = rk3026_boot_isolate(io);
	if (ret) return ret;
	if (!context(io, original, geometry, 0, 0)) return RK3026_BOOT_CONTEXT;
	ret = rk3026_ddr_prepare_300(io);
	if (ret) return ret;
	if (!context(io, original, geometry, 1, 0)) return RK3026_BOOT_CONTEXT;
	ret = rk3026_ddr_geometry_512m(io);
	if (ret) return ret;
	if (!context(io, original, geometry, 1, 0) ||
		io->read(io->context, 0x10128008) != 1) return RK3026_BOOT_CONTEXT;
	/* Small boot-time sanity test across the configured address map.
	 * Write all before reading any so aliasing between these words is caught.
	 */
	static const u32 ram[] = {
		0x60000000, 0x60000004, 0x67f00000, 0x67fffffc,
		0x6fdffffc, 0x6fe00000, 0x70000000, 0x7ffffffc,
	};
	for (u32 pass = 0; pass < 2; ++pass) {
		u32 salt = pass ? 0x5a5aa5a5 : 0xa5a55a5a;
		for (u32 i = 0; i < sizeof(ram)/4; ++i)
			io->write(io->context, ram[i], ram[i] ^ salt);
		for (u32 i = 0; i < sizeof(ram)/4; ++i)
			if (io->read(io->context, ram[i]) != (ram[i] ^ salt)) return RK3026_BOOT_RAM;
	}
	if (!context(io, original, geometry, 1, 0) ||
		io->read(io->context, 0x10128008) != 1) return RK3026_BOOT_CONTEXT;
	/* Publish geometry only after successful initialization on every entry. */
	io->write(io->context, 0x200081cc, 0x6a51);
	if (!context(io, original, 0x6a51, 1, 0)) return RK3026_BOOT_CONTEXT;
	io->write(io->context, 0x20008148, 0x1e000000);
	for (u32 i = 0; i < io->poll_limit; ++i) {
		io->delay_us(io->context, 1);
		u32 request = io->read(io->context, 0x20008148);
		u32 status = io->read(io->context, 0x2000814c);
		if (request & 0x1e00) return RK3026_BOOT_RELEASE;
		if (!(status & 0x079e0000u)) break;
		if (i + 1 == io->poll_limit) return RK3026_BOOT_RELEASE;
	}
	if (!context(io, original, 0x6a51, 1, 1)) return RK3026_BOOT_RELEASE;
	return 0;
}
