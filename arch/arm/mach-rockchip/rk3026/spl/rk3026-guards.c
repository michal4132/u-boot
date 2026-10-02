/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "rk3026-guards.h"
/* Exact reviewed address/value pairs, NOT assumed hardware reset defaults.
 * Byte-indexed ordered lists share these constants across isolation, held
 * preflight and full finalization. No MMIO or policy is implemented here.
 */
const struct rk3026_guard rk3026_guards[RK3026_GUARD_COUNT] = {
	[RK_G_10138000_4100C0C9] = {0x10138000, 0x4100c0c9},
	[RK_G_10138004_9E100100] = {0x10138004, 0x9e100100},
	[RK_G_10138100_0] = {0x10138100, 0x0},
	[RK_G_10138104_2020000] = {0x10138104, 0x2020000},
	[RK_G_10138730_0] = {0x10138730, 0x0},
	[RK_G_1013877C_0] = {0x1013877c, 0x0},
	[RK_G_101387BC_0] = {0x101387bc, 0x0},
	[RK_G_101387FC_0] = {0x101387fc, 0x0},
	[RK_G_10138F60_0] = {0x10138f60, 0x0},
	[RK_G_1013C000_0] = {0x1013c000, 0x0},
	[RK_G_1013C004_501] = {0x1013c004, 0x501},
	[RK_G_1013C008_3030000] = {0x1013c008, 0x3030000},
	[RK_G_10138F80_0] = {0x10138f80, 0x0},

};
