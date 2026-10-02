/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Shared inactive-cache/coherency safety checks for both entry profiles. */
#ifndef RK3026_GUARDS_H
#define RK3026_GUARDS_H
#include "rk3026-ddr.h"
struct rk3026_guard { u32 address, value; };
enum rk3026_guard_id {
	RK_G_10138000_4100C0C9,
	RK_G_10138004_9E100100,
	RK_G_10138100_0,
	RK_G_10138104_2020000,
	RK_G_10138730_0,
	RK_G_1013877C_0,
	RK_G_101387BC_0,
	RK_G_101387FC_0,
	RK_G_10138F60_0,
	RK_G_1013C000_0,
	RK_G_1013C004_501,
	RK_G_1013C008_3030000,
	RK_G_10138F80_0,
	RK3026_GUARD_COUNT
};
extern const struct rk3026_guard rk3026_guards[RK3026_GUARD_COUNT];
_Static_assert(RK3026_GUARD_COUNT <= 256, "Guard index no longer fits u8");
#endif
