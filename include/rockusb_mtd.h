/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef __ROCKUSB_MTD_H
#define __ROCKUSB_MTD_H

#include <linux/types.h>

/* Full-eraseblock image stream; the caller must erase any unused partition tail. */
int rockusb_mtd_open(const char *name, u64 image_bytes);
int rockusb_mtd_write(u64 offset, const void *buf, size_t len);
bool rockusb_mtd_done(void);
void rockusb_mtd_close(void);

#endif
