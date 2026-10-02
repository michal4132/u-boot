/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Native, bounded RK3026 DDR3/300 MHz sequencer shared by NAND and USB SPL.
 * Behavioral reference: board SRAM v1.08. The SRAM caller checks recovery
 * policy and contains other masters before this destructive initialization.
 */
#include "rk3026-ddr.h"

#define CRU   0x20000000u
#define PCTL  0x20004000u
#define GRF   0x20008000u
#define PHY   0x2000a000u
#define MSCH  0x10128000u
#define SCTL  (PCTL + 0x004)
#define STAT  (PCTL + 0x008)
#define MCMD  (PCTL + 0x040)
#define TREFI (PCTL + 0x0d0)

/* PCTL offsets 0xc0..0x144, recovered from SRAM 0x10080b88..0x10080c0f.
 * These are the installed board's 300 MHz parameters, not generic DDR3.
 */
static const u16 timing_300[] = {
	300, 200, 500, 30, 78, 4, 105, 6, 3, 0, 6, 5, 12, 16, 6, 4, 4,
	5, 4, 512, 3, 10, 64, 10000, 1, 5, 5, 3, 12, 30, 256, 0, 4, 0,
};

static int valid(const struct rk3026_ddr_io *io)
{
	return io && io->read && io->write && io->delay_us &&
		   io->poll_limit && io->poll_limit <= 1000000;
}

static u32 rd(const struct rk3026_ddr_io *io, u32 address)
{
	return io->read(io->context, address);
}

static void wr(const struct rk3026_ddr_io *io, u32 address, u32 value)
{
	io->write(io->context, address, value);
}

static void delay(const struct rk3026_ddr_io *io, u32 us)
{
	io->delay_us(io->context, us);
}

static int poll(const struct rk3026_ddr_io *io, u32 address,
		u32 mask, u32 expected, int error)
{
	for (u32 i = 0; i < io->poll_limit; ++i)
		if ((rd(io, address) & mask) == expected)
			return RK3026_DDR_OK;
	return error;
}

static int command(const struct rk3026_ddr_io *io, u32 ranks,
		   u32 opcode, u32 argument)
{
	wr(io, MCMD, 0x80000000u | (ranks << 20) | argument | opcode);
	delay(io, 1);
	return poll(io, MCMD, 0x80000000u, 0, RK3026_DDR_COMMAND_TIMEOUT);
}

/* 0x10081328 / 0x1008135e: all transient states now have bounded waits. */
static int state(const struct rk3026_ddr_io *io, u32 target)
{
	if (!valid(io))
		return RK3026_DDR_BAD_IO;
	for (u32 i = 0; i < io->poll_limit; ++i) {
		u32 current = rd(io, STAT) & 7;
		u32 next;
		int ret;
		if (current == target)
			return RK3026_DDR_OK;
		if (current == 5) { /* LOW_POWER -> ACCESS using WAKEUP. */
			wr(io, SCTL, 4);
			next = 3;
		} else if (current == 0 || (current == 3 && target == 1)) {
			wr(io, SCTL, 1); /* INIT/ACCESS -> CONFIG. */
			next = 1;
		} else if (current == 1 && target == 3) {
			wr(io, SCTL, 2); /* CONFIG -> ACCESS. */
			next = 3;
		} else {
			continue;
		}
		ret = poll(io, STAT, 7, next, RK3026_DDR_STATE_TIMEOUT);
		if (ret)
			return ret;
		if (next == target)
			return RK3026_DDR_OK;
	}
	return RK3026_DDR_STATE_TIMEOUT;
}

int rk3026_ddr_to_config(const struct rk3026_ddr_io *io)
{
	return state(io, 1);
}

int rk3026_ddr_to_access(const struct rk3026_ddr_io *io)
{
	return state(io, 3);
}

/* Fixed post-DPLL setup program. Low two offset bits select write (0),
 * read/OR (1), read/save/clear (2), or read-source/subtract (3).
 * 0xc000.. encodes MSCH; other offsets are from CRU. Three reserved tokens
 * encode delay, timing copy and restoring the saved PHY word.
 * This representation changes no MMIO order, widths, values or delays.
 */
static void setup_registers(const struct rk3026_ddr_io *io)
{
	enum { DELAY = 0xffff, TIMING = 0xfffe, RESTORE = 0xfffd };
	static const u16 offsets[] = {
		0x0124, DELAY, 0x0124, DELAY, 0x0124, DELAY,
		0xa002, DELAY, RESTORE, DELAY,
		0xa2b0, 0xa060, 0xa0d4, 0xa114,
		0x42c4, 0x42c8, 0x42d8, 0x42f0, 0x4270, 0x4264, 0x4244, 0x4248, 0x4290,
		TIMING, 0x4263, 0x4257, 0x40c8, 0x4080, 0x8148, 0x4001,
		0xc014, 0xc00c, 0xa001, 0xa008, 0xa005,
		0xa038, 0xa080, 0xa084, 0xa088, 0xa08c,
	};
	static const u32 values[] = {
		0x0f000f00, 10, 0x0f000c00, 10, 0x0f000000, 10,
		12, 10, 0, 1,
		0, 8, 12, 12,
		5, 3, 3, 0x00070101, 1, 13, 0x808, 0x70000, 0,
		0, 0x000340e8, 0x000140ec, 500, 0x00050021, 0x00800080, 1,
		0x3f, 0x24716310, 0x30, 0, 1,
		0x60, 0xbb, 0xbb, 0x44, 0x44,
	};
	_Static_assert(sizeof(offsets)/sizeof(offsets[0]) == sizeof(values)/sizeof(values[0]),
		       "DDR setup program length mismatch");
	u32 saved = 0;
	for (u32 i = 0; i < sizeof(offsets)/sizeof(offsets[0]); ++i) {
		u32 offset = offsets[i], value = values[i];
		if (offset == DELAY) {
			delay(io, value);
		} else if (offset == TIMING) {
			for (u32 j = 0; j < sizeof(timing_300)/sizeof(timing_300[0]); ++j)
				wr(io, PCTL + 0xc0 + j*4, timing_300[j]);
		} else if (offset == RESTORE) {
			wr(io, PHY, saved);
		} else {
			u32 address = offset >= 0xc000 ?
				MSCH + (offset & 0x3ffcu) : CRU + (offset & ~3u);
			switch (offset & 3) {
			case 1:
				value |= rd(io, address);
				break;
			case 2:
				saved = rd(io, address);
				value = saved & ~value;
				break;
			case 3:
				value = rd(io, CRU + (value & 0xffff)) - (value >> 16);
				break;
			}
			wr(io, address, value);
		}
	}
}

/* 0x100812a0: DESELECT, PRECHARGE, MR2, MR3, MR1, MR0(DLL reset), ZQCL. */
static int jedec(const struct rk3026_ddr_io *io)
{
	/* Opcode and argument occupy disjoint bits; retain their combined word. */
	static const u32 operations[] = {0, 1, 0x40003, 0x60003, 0x20423, 0x3203, 5};
	for (u32 i = 0; i < sizeof(operations) / sizeof(operations[0]); ++i) {
		int ret = command(io, 3, 0, operations[i]);
		if (ret)
			return ret;
		if (!i)
			delay(io, 1);
	}
	return RK3026_DDR_OK;
}

/* 0x100811e0: DQS training with refresh temporarily disabled. */
int rk3026_ddr_train(const struct rk3026_ddr_io *io)
{
	u32 refresh;
	const u32 rank_mask = 3; /* Fixed two-rank board, not retained OS_REG1. */
	int ret;
	if (!valid(io))
		return RK3026_DDR_BAD_IO;
	refresh = rd(io, TREFI);
	wr(io, TREFI, 0);
	wr(io, PHY + 8, (rd(io, PHY + 8) & ~3u) | 1);
	delay(io, 6);
	ret = poll(io, PHY + 0x3e8, 3, 3, RK3026_DDR_TRAINING_TIMEOUT);
	wr(io, PHY + 8, rd(io, PHY + 8) & ~3u);
	if (!ret) {
		u32 commands = rank_mask > 1 ? 4 : 2;
		for (u32 i = 0; i < commands && !ret; ++i)
			ret = command(io, rank_mask, 2, 0);
	}
	/* Unlike the original failure loop, restore refresh on every return. */
	wr(io, TREFI, refresh);
	return ret;
}

/* 0x1008156a..0x1008161c, excluding UART output. Stop BEFORE POWCTL.
 * This prefix may be tested independently; it does not power up/train DRAM.
 */
int rk3026_ddr_setup_300(const struct rk3026_ddr_io *io)
{
	int ret;
	if (!valid(io))
		return RK3026_DDR_BAD_IO;
	/* Discard previous DDR state before changing any possible clock source.
	 * The caller is in SRAM with CPU1/DMA reset and the fabric held idle.
	 * Open only the required DDR/CPU/GRF clocks; preserve unrelated gates.
	 */
	wr(io, CRU + 0x124, 0x0f000f00);
	wr(io, CRU + 0xd0, 0x002c0000);
	wr(io, CRU + 0xe4, 0x00900000);
	delay(io, 10);
	if ((rd(io, CRU + 0x124) & 0x0f00) != 0x0f00 ||
		(rd(io, CRU + 0xd0) & 0x002c) || (rd(io, CRU + 0xe4) & 0x0090))
		return RK3026_DDR_CLOCK_CONTEXT;
	wr(io, CRU + 0xac, 0x01030000); /* DPLL, DDRPHY2X /1, while reset. */
	if (rd(io, CRU + 0xac) & 0x0103)
		return RK3026_DDR_CLOCK_CONTEXT;
	ret = rk3026_boot_clocks(io);
	if (ret)
		return ret;
	/* DPLL 600 MHz supplies the board's 300 MHz DDR clock. */
	wr(io, CRU + 0x40, 0x00100000); /* DPLL slow mode. */
	if (rd(io, CRU + 0x40) & 0x10)
		return RK3026_DDR_CLOCK_CONTEXT;
	wr(io, CRU + 0x10, 0xffff304b); /* Also leave inherited bypass mode. */
	wr(io, CRU + 0x14, 0xffff1041); /* Integer mode, powered up, out of reset. */
	ret = RK3026_DDR_PLL_TIMEOUT;
	for (u32 i = 0; i < io->poll_limit; ++i) {
		delay(io, 1);
		if (rd(io, CRU + 0x14) & (1u << 10)) {
			ret = RK3026_DDR_OK;
			break;
		}
	}
	if (ret)
		return ret; /* Do not switch to an unlocked PLL. */
	wr(io, CRU + 0x40, 0x00100010);
	if (!(rd(io, CRU + 0x40) & 0x10))
		return RK3026_DDR_CLOCK_CONTEXT;
	setup_registers(io);
	return RK3026_DDR_OK;
}

/* Full 0x1008156a sequence, excluding UART and geometry discovery. */
int rk3026_ddr_prepare_300(const struct rk3026_ddr_io *io)
{
	int ret = rk3026_ddr_setup_300(io);
	if (ret)
		return ret;
	wr(io, PCTL + 0x44, 1);
	ret = poll(io, PCTL + 0x48, 1, 1, RK3026_DDR_POWER_TIMEOUT);
	if (!ret)
		ret = jedec(io);
	if (!ret)
		ret = rk3026_ddr_to_config(io);
	if (!ret)
		ret = rk3026_ddr_to_access(io);
	if (!ret)
		ret = rk3026_ddr_train(io);
	return ret;
}

/* 0x100814b6(2 ranks, 14 rows, 3 bank bits, 10 columns) selects MSCH map 1.
 * This only selects the address map; it does not test capacity or write OS_REG1.
 */
int rk3026_ddr_geometry_512m(const struct rk3026_ddr_io *io)
{
	int ret = rk3026_ddr_to_config(io);
	if (!ret) {
		wr(io, MSCH + 8, 1);
		ret = rk3026_ddr_to_access(io);
	}
	return ret;
}
