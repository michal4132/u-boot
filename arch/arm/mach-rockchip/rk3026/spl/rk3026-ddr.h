/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef RK3026_DDR_H
#define RK3026_DDR_H

#include <linux/types.h>

/* Callback interface shared by the BootROM-return SPL and offline tests.
 * An SRAM-only caller must provide ordered MMIO and calibrated delays.
 * No watchdog is required; an unrecoverable hardware stall needs a reset.
 * poll_limit bounds status reads, not elapsed microseconds or bus stalls.
 */
struct rk3026_ddr_io {
	void *context;
	u32 (*read)(void *context, u32 address);
	void (*write)(void *context, u32 address, u32 value);
	void (*delay_us)(void *context, u32 microseconds);
	u32 poll_limit;
};

/* SRAM-only, masters isolated and DDR reset asserted. Reestablish ROM-compatible
 * CPU/peripheral clocks (CPU 192 MHz) regardless of inherited clock settings.
 */
int rk3026_boot_clocks(const struct rk3026_ddr_io *io);

enum rk3026_ddr_result {
	RK3026_DDR_OK = 0,
	RK3026_DDR_BAD_IO = -1,
	RK3026_DDR_PLL_TIMEOUT = -2,
	RK3026_DDR_POWER_TIMEOUT = -3,
	RK3026_DDR_COMMAND_TIMEOUT = -4,
	RK3026_DDR_STATE_TIMEOUT = -5,
	RK3026_DDR_TRAINING_TIMEOUT = -6,
	RK3026_DDR_CLOCK_CONTEXT = -9,
};

/* Common destructive initialization: CPU/peripheral clocks, DDR reset,
 * DPLL, board timings, JEDEC commands and training. The caller must execute
 * in SRAM, contain other masters, and check geometry/RAM before ROM handoff.
 * This must NEVER run from live DDR on the board.
 */
int rk3026_ddr_prepare_300(const struct rk3026_ddr_io *io);
/* Destructive prefix only: DPLL, resets, PHY, DFI/timings and MSCH.
 * Stops before PCTL POWCTL, JEDEC commands, state changes and DQS training.
 * No RAM access or DDR-ready claim; the same SRAM prerequisites apply.
 */
int rk3026_ddr_setup_300(const struct rk3026_ddr_io *io);
int rk3026_ddr_train(const struct rk3026_ddr_io *io);
int rk3026_ddr_to_config(const struct rk3026_ddr_io *io);
int rk3026_ddr_to_access(const struct rk3026_ddr_io *io);
int rk3026_ddr_geometry_512m(const struct rk3026_ddr_io *io);

#endif
