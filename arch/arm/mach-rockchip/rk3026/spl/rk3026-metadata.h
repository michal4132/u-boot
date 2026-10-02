/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef RK3026_METADATA_H
#define RK3026_METADATA_H
#include "rk3026-ddr.h"

/* Boot-mode selection and DDR metadata preparation, independent of entry path.
 * SRAM-only, caches/MMU off; boot-mode requests have not been consumed.
 * Success permits NO DDR access: CPU1/DMA/cache/fabric isolation is not tested.
 */
enum rk3026_metadata_result {
	RK3026_METADATA_OK = 0,
	RK3026_METADATA_SCRATCH = -53,
	RK3026_METADATA_READBACK = -54,
};

/* Writes only OS_REG2's low byte and the whole owned OS_REG1. Leaves OS0/5/6/7
 * and the boot-mode request unchanged; never publishes DDR ready.
 * No retries/rollback on a failed readback. Never feeds or disables watchdog.
 */
int rk3026_boot_metadata(const struct rk3026_ddr_io *io,
			const u32 original[8]);
#endif
