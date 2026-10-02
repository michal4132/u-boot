/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * RK3026 BootROM calls the DDR stage in SVC (storage) or IRQ (USB).
 * Use the normal ARM startup hooks, like RK3066, but preserve both the
 * caller's bank and the suspended SVC bank before crt0 installs its stack.
 * No ROM stack space, initialized BSS, DDR, or C runtime is needed here.
 */
#include <linux/linkage.h>

#define ROM_SP		32
#define ROM_LR		36
#define ROM_CPSR		40
#define ROM_SVC_SP	44
#define ROM_SVC_LR	48
#define ROM_CONTEXT_SIZE	52

	.arm
	.section .text.save_boot_params, "ax"
ENTRY(save_boot_params)
	mrs	r1, cpsr
	and	r2, r1, #0x1f
	cmp	r2, #0x12		/* IRQ */
	cmpne	r2, #0x13		/* SVC */
	bne	rk3026_brom_halt	/* USB ROM ignores failure return values. */
	cpsid	if
	ldr	r0, =rk3026_brom_context
	stmia	r0, {r4-r11}
	str	sp, [r0, #ROM_SP]
	str	lr, [r0, #ROM_LR]
	str	r1, [r0, #ROM_CPSR]
	cps	#0x13
	str	sp, [r0, #ROM_SVC_SP]
	str	lr, [r0, #ROM_SVC_LR]
	b	save_boot_params_ret
ENDPROC(save_boot_params)
	.ltorg

/* Invalid entry cannot use a C stack or safely resume the ROM caller. */
ENTRY(rk3026_brom_halt)
	cpsid	if
1:	b	1b
ENDPROC(rk3026_brom_halt)

	.section .text.back_to_bootrom, "ax"
ENTRY(back_to_bootrom)
	/* BROM_BOOT_NEXTSTAGE = 1; other commands reject/enter download. */
	cmp	r0, #1
	moveq	r0, #0
	movne	r0, #1
	ldr	r1, =rk3026_brom_context
	ldr	r2, [r1, #ROM_CPSR]
	/* All SPL C code runs in SVC with IRQ/FIQ masked. No stack use below. */
	ldr	sp, [r1, #ROM_SVC_SP]
	ldr	lr, [r1, #ROM_SVC_LR]
	orr	r3, r2, #0xc0
	msr	cpsr_c, r3		/* Select the caller bank, still masked. */
	ldr	sp, [r1, #ROM_SP]
	ldr	lr, [r1, #ROM_LR]
	ldmia	r1, {r4-r11}
	msr	cpsr_c, r2		/* Restore caller interrupt masks last. */
	bx	lr			/* Ordinary ROM call, not exception return. */
ENDPROC(back_to_bootrom)
	.ltorg

	/* Initialized by save_boot_params(), never cleared by crt0. */
	.section .boot_context, "aw", %nobits
	.balign 4
	.type rk3026_brom_context, %object
rk3026_brom_context:
	.space ROM_CONTEXT_SIZE
	.size rk3026_brom_context, . - rk3026_brom_context
