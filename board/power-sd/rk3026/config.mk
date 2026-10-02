# SPDX-License-Identifier: GPL-2.0+
# Test each value explicitly: an unrelated SPL build also has XPL_BUILD=y.
ifeq ($(CONFIG_ROCKCHIP_RK3026_SPL_NAND):$(CONFIG_XPL_BUILD),y:)
# Binman owns packaging; retain the physical slot limit for direct make too.
PHONY += rk3026-idb-check
all: rk3026-idb-check
rk3026-idb-check: .binman_stamp
	@test -s idbloader.img
	@$(call size_check,idbloader.img,1048576)
endif
