/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef RK3026_ISOLATION_H
#define RK3026_ISOLATION_H
#include "rk3026-ddr.h"

/* SRAM-only caller: CPU0, ACTLR=0, caches/MMU off, entry metadata checked,
 * retained-state markers published. Not a complete DDR permission gate.
 * Leave CPU1/PL330 reset and PERI/VIO/VPU/GPU held idle on success; never access
 * peripheral watchdog or PL330 after requesting idle. Every failure returns
 * to the SRAM caller; no retries, rollback, or reset deassertion.
 */
enum rk3026_isolation_result {
	RK3026_ISOLATION_OK = 0,
	RK3026_ISOLATION_CPU_RESET = -62,
	RK3026_ISOLATION_DMA_RESET = -63,
	RK3026_ISOLATION_CACHE = -64,
	RK3026_ISOLATION_IDLE = -66,
	RK3026_ISOLATION_BAD_IO = -67,
};

/* Never samples retained DDR state.
 * Readback proves control latches/selected acknowledgements, not all-master
 * drain or successful recovery from an actual DDR bus stall.
 */
int rk3026_boot_isolate(const struct rk3026_ddr_io *io);
#endif
