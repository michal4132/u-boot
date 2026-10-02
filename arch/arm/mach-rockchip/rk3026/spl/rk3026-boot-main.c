/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "rk3026-boot-ddr.h"
#include <asm/arch-rockchip/bootrom.h>
#include <hang.h>

static u32 read_io(void *unused, u32 a)
{
	u32 v;

	(void)unused;
	__asm__ volatile("dsb sy" ::: "memory");
	v = *(volatile const u32 *)a;
	__asm__ volatile("dsb sy" ::: "memory");
	return v;
}

static void write_io(void *unused, u32 a, u32 v)
{
	(void)unused;
	__asm__ volatile("dsb sy" ::: "memory");
	*(volatile u32 *)a = v;
	__asm__ volatile("dsb sy\n\tisb" ::: "memory");
}

static void delay_io(void *unused, u32 us)
{
	(void)unused;
	((void (*)(u32))0x64c)(us);
}

static int rk3026_boot_main(void)
{
	const struct rk3026_ddr_io io = {0, read_io, write_io, delay_io, 1000};
	u32 midr, mpidr, actlr, sctlr, cpsr, original[8];

	__asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
	__asm__ volatile("mrc p15, 0, %0, c0, c0, 0" : "=r"(midr));
	__asm__ volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(mpidr));
	__asm__ volatile("mrc p15, 0, %0, c1, c0, 1" : "=r"(actlr));
	__asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(sctlr));
	if (midr != 0x414fc091 || mpidr != 0x80000000 || actlr || (sctlr & 0x1005) ||
	    (cpsr & 0x1f) != 0x13)
		return RK3026_BOOT_CONTEXT;
	for (u32 i = 0; i < 8; ++i)
		original[i] = read_io(0, 0x200081c8 + 4 * i);
	/* Stop an inherited watchdog with its peripheral reset (SRST_WDT=86).
	 * Clearing DW_WDT_CR alone cannot disable every hardware configuration.
	 * Leave its clock available, but never enable or feed it during boot. */
	write_io(0, 0x200000d8, 0x00090000);
	write_io(0, 0x200000ec, 0x80000000);
	write_io(0, 0x20000124, 0x00400040);
	delay_io(0, 1);
	write_io(0, 0x20000124, 0x00400000);
	if ((read_io(0, 0x20000124) & 0x40) || (read_io(0, 0x2004c000) & 1))
		return RK3026_BOOT_CONTEXT;
	return rk3026_boot_ddr(&io, original);
}

/* As on RK3036, normal ARM crt0 calls board_init_f; ROM loads U-Boot. */
void board_init_f(unsigned long dummy)
{
	int result;

	(void)dummy;
	result = rk3026_boot_main();
	if (result && result != RK3026_BOOT_DOWNLOAD) {
		/* USB ROM ignores r0: never return with unusable DDR. */
		__asm__ volatile("cpsid if" ::: "memory");
		hang();
	}
	back_to_bootrom(result ? BROM_BOOT_ENTER_DNL : BROM_BOOT_NEXTSTAGE);
	hang();
}
