/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Common SRAM clock initialization. Masters must be contained and DDR held
 * in reset. No NAND/USB controller accesses and no boot-source inference.
 * Follow ROM 0x678/0x6a4, with bounded PLL lock checks before selecting PLLs.
 */
#include "rk3026-boot-ddr.h"

#define CRU 0x20000000u
#define CAL 0x10080000u
#define RD(a) io->read(io->context, (a))
#define WR(a, v) io->write(io->context, (a), (v))

int rk3026_boot_clocks(const struct rk3026_ddr_io *io)
{
	/* Select the oscillator BEFORE changing dividers or live PLL settings.
	 * DPLL is handled separately with its controller/PHY held in reset.
	 */
	WR(CRU + 0x40, 0x10010000); /* APLL/GPLL only; leave CPLL untouched. */
	if (RD(CRU + 0x40) & 0x1001)
		return RK3026_BOOT_CONTEXT;
	WR(CRU + 0x44, 0x3f9f0000);
	WR(CRU + 0x48, 0xf31f0003);
	WR(CRU + 0x6c, 0xb31f0000);
	WR(CAL, 24);
	if ((RD(CRU + 0x44) & 0x3f9f) ||
		(RD(CRU + 0x48) & 0xf31f) != 3 ||
		(RD(CRU + 0x6c) & 0xb31f) || RD(CAL) != 24)
		return RK3026_BOOT_CONTEXT;
	WR(CRU, 0xffff2080);
	WR(CRU + 4, 0xffff1084);
	WR(CRU + 0x30, 0xffff4080);
	WR(CRU + 0x34, 0xffff1084);
	io->delay_us(io->context, 1000);
	for (u32 i = 0; ; ++i) {
		if (i == io->poll_limit) return RK3026_DDR_PLL_TIMEOUT;
		io->delay_us(io->context, 1);
		u32 locks = RD(CRU + 4) & RD(CRU + 0x34);
		if (locks & 0x400) break;
	}
	WR(CRU + 0x48, 0x73003100);
	WR(CRU + 0x6c, 0x30001000);
	WR(CRU + 0x40, 0x10011001);
	/* Only the ROM delay-calibration word is owned here. */
	WR(CAL, 192);
	if (RD(CRU) != 0x2080 || RD(CRU + 4) != 0x1484 ||
		RD(CRU + 0x30) != 0x4080 || RD(CRU + 0x34) != 0x1484 ||
		(RD(CRU + 0x40) & 0x1001) != 0x1001 ||
		(RD(CRU + 0x44) & 0x3f9f) ||
		(RD(CRU + 0x48) & 0xf31f) != 0x3103 ||
		(RD(CRU + 0x6c) & 0xb31f) != 0x1000 || RD(CAL) != 192)
		return RK3026_BOOT_CONTEXT;
	return 0;
}
