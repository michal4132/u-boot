// SPDX-License-Identifier: GPL-2.0+
/* Power SD RK3026: loader-entered and native BootROM-return boot. */

#include <asm/barriers.h>
#include <asm/gic.h>
#include <asm/global_data.h>
#include <asm/io.h>
#include <init.h>
#include <log.h>
#include <usb_cdc_acm.h>
#include <linux/errno.h>

DECLARE_GLOBAL_DATA_PTR;

#define RK3026_CRU_BASE		0x20000000
#define RK3026_GRF_BASE		0x20008000
#define RK3026_WDT_BASE		0x2004c000
#define RK3026_SDRAM_BASE	0x60000000
#define RK3026_SDRAM_SIZE	0x20000000
#define RK3026_USABLE_TOP	0x6fe00000

#if defined(CONFIG_SPL) && !defined(CONFIG_XPL_BUILD)
#define RK3026_GICC_BASE		0x1013c100
#define RK3026_GICD_BASE		0x1013d000
#define RK3026_ROM_USB_IRQ	42
#define RK3026_GIC_MAX_BANKS	5

static void rk3026_finish_rom_usb_irq(void)
{
	const u32 usb = 1U << (RK3026_ROM_USB_IRQ % 32);
	u32 banks, bank, active, priority, running;

	/*
	 * Captured RK3026 ROM: IAR at 0x2238 acknowledges USB IRQ42, then
	 * Code472 calls our non-returning payload at 0x2104 before the handler's
	 * EOIR at 0x224c. Its exit path only disables IRQ42 (0x22c0). Complete
	 * that inherited interrupt, not any new one: reading IAR would ACK one.
	 * Cortex-A9 GICv1 has no writable active-clear registers.
	 *
	 * Native SPL holds CPU1 in reset, and ARM startup masks IRQ/FIQ here.
	 * Require IRQ42 to be the sole active interrupt and current priority;
	 * an unfamiliar/nested state must remain untouched. Comparing the raw
	 * priority is conservative if BPR masks any nonzero subpriority bits.
	 * NAND entry normally has no active USB IRQ and is a no-op. Returning
	 * SPL must leave the ROM handler's own EOI intact, hence the full-only
	 * native-boot gate above.
	 */
	if (!(readl(RK3026_GICD_BASE + GICD_ISACTIVERn + 4) & usb) ||
	    (readl(RK3026_GICD_BASE + GICD_ISENABLERn + 4) & usb) ||
	    !(readl(RK3026_GICC_BASE + GICC_CTLR) & 1))
		return;

	banks = (readl(RK3026_GICD_BASE + GICD_TYPER) & 0x1f) + 1;
	if (banks < 2 || banks > RK3026_GIC_MAX_BANKS)
		return;
	for (bank = 0; bank < banks; bank++) {
		active = readl(RK3026_GICD_BASE + GICD_ISACTIVERn + bank * 4);
		if (active != (bank == RK3026_ROM_USB_IRQ / 32 ? usb : 0))
			return;
	}
	priority = readb(RK3026_GICD_BASE + GICD_IPRIORITYRn +
			 RK3026_ROM_USB_IRQ);
	running = readl(RK3026_GICC_BASE + GICC_RPR) & 0xff;
	if (running == 0xff || running != priority)
		return;

	writel(RK3026_ROM_USB_IRQ, RK3026_GICC_BASE + GICC_EOIR);
	dsb();
	active = readl(RK3026_GICD_BASE + GICD_ISACTIVERn + 4);
	running = readl(RK3026_GICC_BASE + GICC_RPR) & 0xff;
	if ((active & usb) || running != 0xff)
		log_err("RK3026: ROM USB IRQ remains active after EOI\n");
}
#endif

int board_early_init_f(void)
{
	/* Also accept a full-stage launch from an older loader with WDT active. */
	writel(0x00090000, RK3026_CRU_BASE + 0xd8);
	writel(0x80000000, RK3026_CRU_BASE + 0xec);
	writel(0x00400040, RK3026_CRU_BASE + 0x124);
	dsb();
	if (!(readl(RK3026_CRU_BASE + 0x124) & 0x40))
		return -EIO;
	writel(0x00400000, RK3026_CRU_BASE + 0x124);
	dsb();
	if (readl(RK3026_WDT_BASE) & 1)
		return -EIO;
#if defined(CONFIG_SPL) && !defined(CONFIG_XPL_BUILD)
	rk3026_finish_rom_usb_irq();
#endif
	/* Proven RK3026 timer/USB sequence shared with the mainline port. */
	writel(0x00300000, RK3026_CRU_BASE + 0x4c); /* timer0/1 xin24m */
	writel(0x00230000, RK3026_CRU_BASE + 0xd4); /* timers and PHY0 */
	writel(0x20000000, RK3026_CRU_BASE + 0xe4); /* OTG0 AHB */
	writel(0x00800000, RK3026_CRU_BASE + 0xec); /* timer pclk */
	writel(0x0c000000, RK3026_CRU_BASE + 0xf4); /* USB AHB fabric */
	writel(0x30000000, RK3026_GRF_BASE + 0x190); /* USB UART bypass off */
	writel(0x00010000, RK3026_GRF_BASE + 0x17c); /* PHY0 exit suspend */
	writel(0x00070007, RK3026_GRF_BASE + 0x280); /* PHY pre-emphasis */
#if CONFIG_IS_ENABLED(ROCKCHIP_NAND)
	/* NAND shares the already-established AHB clock; no PLL changes. */
	writel(0x02000000, RK3026_CRU_BASE + 0xe4);
	writel(0xffff5555, RK3026_GRF_BASE + 0xc4);
	writel(0xffff5555, RK3026_GRF_BASE + 0xc8);
#endif
	dsb();
	return 0;
}

int dram_init(void)
{
	/* SPL configures two 256 MiB ranks. */
	gd->ram_base = RK3026_SDRAM_BASE;
	gd->ram_size = RK3026_SDRAM_SIZE;
	return 0;
}

phys_addr_t board_get_usable_ram_top(phys_size_t total_size)
{
	/* Keep the Linux ramoops reservation outside relocated U-Boot. */
	return RK3026_USABLE_TOP;
}

#if CONFIG_IS_ENABLED(CMD_BOOTZ)
void board_quiesce_devices(void)
{
	/*
	 * Linux will take over this DWC2 controller; retire the ACM gadget first.
	 */
	if (CONFIG_IS_ENABLED(USB_FUNCTION_ACM))
		usb_acm_suspend();
}
#endif

void reset_cpu(void)
{
	/* Reset without changing the boot mode selected by the caller.
	 * U-Boot's common boot-mode handler restores BOOT_NORMAL during boot.
	 * The watchdog is only the reset actuator, never a boot-time timer.
	 */
	writel(0x00090000, RK3026_CRU_BASE + 0xd8);
	writel(0x80000000, RK3026_CRU_BASE + 0xec);

	writel(0, RK3026_WDT_BASE + 4);
	writel(0x11, RK3026_WDT_BASE);
	writel(0x76, RK3026_WDT_BASE + 12);
	dsb();
	for (;;)
		;
}
