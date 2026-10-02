// SPDX-License-Identifier: GPL-2.0+ OR BSD-3-Clause
/*
 * Test derived from:
 * /test/dm/host.c
 * Copyright 2022 Google LLC
 * Written by Simon Glass <sjg@chromium.org>
 *
 * Copyright (C) 2023 Johan Jonker <jbx6244@gmail.com>
 */

#include <blk.h>
#include <asm/unaligned.h>
#include <dm.h>
#include <fs.h>
#include <part.h>
#include <rkmtd.h>
#include <asm/test.h>
#include <dm/device-internal.h>
#include <dm/devres.h>
#include <dm/test.h>
#include <linux/mtd/mtd.h>
#include <test/test.h>
#include <test/ut.h>

#define RW_BUF_SIZE	12 * 512

/* Exercise the actual MTD transaction, including the blank-media case. */
struct rkmtd_fake {
	u8 *pages;
	int erases, writes, reads;
	int erase_error, write_error, read_error;
	u32 bad_blocks, erased_blocks;
	bool corrupt, short_read, abort_link, bad_metadata, zero_cross_link;
};

static int fake_read(struct mtd_info *mtd, loff_t addr, struct mtd_oob_ops *ops)
{
	struct rkmtd_fake *fake = mtd->priv;
	u32 row = addr / mtd->writesize;
	u8 *p;

	fake->reads++;
	if (row >= 4096)
		return -ERANGE;
	if (row < 512 || row >= 1536) {
		memset(ops->datbuf, 0xff, ops->len);
		memset(ops->oobbuf, 0xff, ops->ooblen);
	} else {
		p = fake->pages + (row - 512) * (mtd->writesize + mtd->oobsize);
		memcpy(ops->datbuf, p, ops->len);
		memcpy(ops->oobbuf, p + mtd->writesize, ops->ooblen);
	}
	ops->retlen = fake->short_read ? 0 : ops->len;
	ops->oobretlen = ops->ooblen;
	if (fake->corrupt)
		ops->datbuf[0] ^= 1;
	if (fake->abort_link && row == 514)
		memset(ops->oobbuf + 28, 0xff, 4);
	if (fake->bad_metadata)
		ops->oobbuf[0] = 0;
	if (fake->zero_cross_link && row == 761)
		memset(ops->oobbuf + 28, 0, 4);
	return fake->read_error;
}

static int fake_write(struct mtd_info *mtd, loff_t addr, struct mtd_oob_ops *ops)
{
	struct rkmtd_fake *fake = mtd->priv;
	u32 row = addr / mtd->writesize;
	u8 *p;

	fake->writes++;
	if (row < 512 || row >= 1536)
		return -ERANGE;
	if (fake->write_error)
		return fake->write_error;
	p = fake->pages + (row - 512) * (mtd->writesize + mtd->oobsize);
	memcpy(p, ops->datbuf, ops->len);
	memcpy(p + mtd->writesize, ops->oobbuf, ops->ooblen);
	ops->retlen = ops->len;
	ops->oobretlen = ops->ooblen;
	return 0;
}

static int fake_erase(struct mtd_info *mtd, struct erase_info *info)
{
	struct rkmtd_fake *fake = mtd->priv;
	u32 block = info->addr / mtd->erasesize;

	fake->erases++;
	if (block < 2 || block > 5 || info->addr % mtd->erasesize ||
	    info->len != mtd->erasesize || info->scrub)
		return -ERANGE;
	if (fake->erase_error)
		return fake->erase_error;
	fake->erased_blocks |= BIT(block);
	memset(fake->pages + (block - 2) * 256 * (mtd->writesize + mtd->oobsize),
	       0xff, 256 * (mtd->writesize + mtd->oobsize));
	return 0;
}

static int fake_bad(struct mtd_info *mtd, loff_t addr)
{
	struct rkmtd_fake *fake = mtd->priv;

	return !!(fake->bad_blocks & BIT(addr / mtd->erasesize));
}

static int fake_setup(struct udevice *dev)
{
	struct rkmtd_dev *plat = dev_get_plat(dev);
	struct rkmtd_fake *fake = devm_kzalloc(dev, sizeof(*fake), GFP_KERNEL);
	struct mtd_info *mtd = plat->mtd;

	if (!fake)
		return -ENOMEM;
	fake->pages = devm_kmalloc(dev, 1024 * (mtd->writesize + mtd->oobsize), GFP_KERNEL);
	if (!fake->pages)
		return -ENOMEM;
	memset(fake->pages, 0xff, 1024 * (mtd->writesize + mtd->oobsize));
	mtd->priv = fake;
	mtd->_read_oob = fake_read;
	mtd->_write_oob = fake_write;
	mtd->_erase = fake_erase;
	mtd->_block_isbad = fake_bad;
	plat->boot_blks = 16;
	mtd->size = (u64)plat->boot_blks * mtd->erasesize;
	plat->idblock = devm_kcalloc(dev, plat->boot_blks, sizeof(*plat->idblock), GFP_KERNEL);
	if (!plat->idblock)
		return -ENOMEM;
	plat->write_start = 2;
	return 0;
}

static void fake_image(u8 *image, unsigned int size)
{
	struct sector0 *hdr = (void *)image;
	int i;

	memset(image, 0, size);
	for (i = BLK_SIZE; i < size; i++)
		image[i] = i;
	hdr->magic = cpu_to_le32(0x0ff0aa55);
	hdr->boot_code1_offset = cpu_to_le16(4);
	hdr->flash_data_size = cpu_to_le16(4);
	hdr->flash_boot_size = cpu_to_le16(size / 512 - 4);
	rkmtd_rc4(image, 512);
}

/* Basic test of the RKMTD interface */
static int dm_test_rkmtd(struct unit_test_state *uts)
{
	struct udevice *dev, *part, *chk, *blk;
	char write[RW_BUF_SIZE], read[RW_BUF_SIZE];
	static const char label[] = "test";
	struct rkmtd_dev *plat;
	struct blk_desc *desc;
	struct sector0 *sec0;
	struct disk_partition info;
	int i;

	ut_asserteq(-ENODEV, uclass_first_device_err(UCLASS_RKMTD, &dev));
	ut_asserteq(-ENODEV, uclass_first_device_err(UCLASS_PARTITION, &part));

	ut_assertok(rkmtd_create_device(label, &dev));

	/* Check that the plat data has been allocated */
	plat = dev_get_plat(dev);
	ut_asserteq_str("test", plat->label);
	ut_assert(label != plat->label);

	/* Attach RKMTD driver */
	ut_assertok(rkmtd_attach(dev));
	ut_assertok(uclass_first_device_err(UCLASS_RKMTD, &chk));
	ut_asserteq_ptr(chk, dev);

	/* Get RKMTD block device */
	ut_assertok(blk_get_from_parent(dev, &blk));
	ut_assertok(device_probe(blk));

	/* There should be a GPT partition table in this device */
	ut_asserteq(0, uclass_first_device_err(UCLASS_PARTITION, &part));

	/* Write a boot block and verify that we get the same data back */
	desc = dev_get_uclass_plat(blk);
	ut_asserteq(true, desc->removable);
	ut_asserteq(LBA, desc->lba);
	ut_asserteq(1, part_get_info_by_name(desc, "loader1", &info));
	ut_asserteq_str("loader1", info.name);
	ut_asserteq(64, info.start);
	ut_asserteq(2048, info.size);

	memset(write, '\0', BLK_SIZE);

	for (i = BLK_SIZE; i < sizeof(write); i++)
		write[i] = i;

	sec0 = (struct sector0 *)write;
	sec0->magic = 0x0FF0AA55;
	sec0->rc4_flag = 0;
	sec0->boot_code1_offset = 4;
	sec0->boot_code2_offset = 4;
	sec0->flash_data_size = 4;
	sec0->flash_boot_size = 8;

	rkmtd_rc4(write, 512);
	ut_asserteq(RK_TAG, sec0->magic);
	ut_assertok(fake_setup(dev));

	ut_asserteq(12, blk_dwrite(desc, 64, 12, write));
	ut_asserteq(12, blk_dread(desc, 64, 12, read));
	ut_asserteq_mem(write, read, RW_BUF_SIZE);

	ut_assertok(rkmtd_detach(dev));

	ut_asserteq(-ENODEV, blk_get_from_parent(dev, &blk));
	ut_assertok(device_unbind(dev));

	return 0;
}
DM_TEST(dm_test_rkmtd, UTF_SCAN_FDT);

static int dm_test_rkmtd_guarded_update(struct unit_test_state *uts)
{
	u8 image[RW_BUF_SIZE];
	struct udevice *dev, *blk;
	struct rkmtd_dev *plat;
	struct rkmtd_fake *fake;
	struct blk_desc *desc;
	int scenario;

	for (scenario = 0; scenario < 16; scenario++) {
		ut_assertok(rkmtd_create_attach_mtd("guard", &dev));
		ut_assertok(fake_setup(dev));
		plat = dev_get_plat(dev);
		fake = plat->mtd->priv;
		ut_assertok(blk_get_from_parent(dev, &blk));
		desc = dev_get_uclass_plat(blk);
		fake_image(image, sizeof(image));
		if (scenario == 0) {
			/* A complete image commits without a separate arm command. */
			ut_asserteq(12, blk_dwrite(desc, 64, 12, image));
		} else {
			switch (scenario) {
			case 1:
				plat->boot_blks = 5; /* full slot does not fit */
				break;
			case 2:
				image[0] ^= 1; /* invalid header */
				break;
			case 3:
				fake->erase_error = -EIO;
				break;
			case 4:
				fake->write_error = -EIO;
				break;
			case 5:
				fake->read_error = -EBADMSG;
				break;
			case 6:
				fake->read_error = -EUCLEAN;
				break;
			case 7:
				fake->short_read = true;
				break;
			case 8:
				fake->corrupt = true;
				break;
			case 9:
				fake->bad_blocks = BIT(2);
				break;
			case 14:
				fake->abort_link = true;
				break;
			case 15:
				fake->bad_metadata = true;
				break;
			default:
				break;
			}
			if (scenario == 12 || scenario == 13) {
				/* Oversized packet / write outside the virtual loader area. */
				ut_asserteq(0, blk_dwrite(desc, scenario == 12 ? 64 : 0,
						 scenario == 12 ? 13 : 12, image));
			} else if (scenario == 10 || scenario == 11) {
				ut_asserteq(4, blk_dwrite(desc, 64, 4, image));
				ut_asserteq(0, fake->erases);
				/* Reject a gap or replay; do not commit an incomplete image. */
				ut_asserteq(0, blk_dwrite(desc, scenario == 10 ? 69 : 64,
						 4, image));
			} else {
				ut_asserteq(scenario == 6 ? 12 : 0,
					   blk_dwrite(desc, 64, 12, image));
			}
		}
		if (scenario == 1 || scenario == 2 || (scenario >= 9 && scenario <= 13))
			ut_asserteq(0, fake->erases);
		else
			ut_asserteq(1, fake->erases);
		/* Successful uploads can repeat; failed transactions require rebind. */
		ut_asserteq(scenario == 0 || scenario == 6 ? 12 : 0,
			   blk_dwrite(desc, 64, 12, image));
		ut_assertok(rkmtd_detach(dev));
		ut_assertok(device_unbind(dev));
	}
	return 0;
}
DM_TEST(dm_test_rkmtd_guarded_update, UTF_SCAN_FDT);

static int dm_test_rkmtd_mlc(struct unit_test_state *uts)
{
	struct udevice *dev, *blk;
	struct rkmtd_dev *plat;
	struct rkmtd_fake *fake;
	struct blk_desc *desc;
	u8 *image, *read;
	unsigned int i, block;

	ut_assertok(rkmtd_create_attach_mtd("mlc", &dev));
	ut_assertok(fake_setup(dev));
	plat = dev_get_plat(dev);
	fake = plat->mtd->priv;
	ut_assertok(blk_get_from_parent(dev, &blk));
	desc = dev_get_uclass_plat(blk);
	image = devm_kmalloc(dev, BUF_SIZE, GFP_KERNEL);
	read = devm_kmalloc(dev, BUF_SIZE, GFP_KERNEL);
	ut_assertnonnull(image);
	ut_assertnonnull(read);
	fake_image(image, BUF_SIZE);
	/* Maximum-size image, fragmented into single-sector USB writes. */
	for (i = 0; i < BUF_SIZE / 512; i++) {
		ut_asserteq(0, fake->erases);
		ut_asserteq(1, blk_dwrite(desc, 64 + i, 1, image + i * 512));
		if (!i)
			ut_asserteq(0, blk_dread(desc, 64, 1, read));
	}
	ut_asserteq(4, fake->erases);
	ut_asserteq(0x3c, fake->erased_blocks);
	ut_asserteq(512, fake->writes);
	ut_asserteq(2048, blk_dread(desc, 64, 2048, read));
	ut_asserteq_mem(image, read, BUF_SIZE);
	/* MLC upper pages 6/7 must remain physically untouched. */
	for (block = 0; block < 4; block++)
		for (i = 6 * (8192 + 744); i < 8 * (8192 + 744); i++)
			ut_asserteq(0xff, fake->pages[block * 256 * (8192 + 744) + i]);
	ut_asserteq_mem(image + 6 * BLK_SIZE,
		       fake->pages + 8 * (8192 + 744), BLK_SIZE);
	/* Cross-block links are relative to the original header, not each block. */
	for (block = 0; block < 3; block++)
		ut_asserteq(((block + 1) * 256 - 1) * 4,
			   get_unaligned_le32(fake->pages + (block * 256 +
			   plat->page_table[127]) * (8192 + 744) + 8192 + 28));
	/* Last payload link must be zero, not the ROM's abort value. */
	ut_asserteq(0, get_unaligned_le32(fake->pages +
		       (768 + plat->page_table[127]) * (8192 + 744) + 8192 + 28));
	ut_assertok(rkmtd_detach(dev));
	ut_assertok(device_unbind(dev));
	return 0;
}
DM_TEST(dm_test_rkmtd_mlc, UTF_SCAN_FDT);

static int dm_test_rkmtd_multiblock_failure(struct unit_test_state *uts)
{
	struct udevice *dev, *blk;
	struct rkmtd_dev *plat;
	struct rkmtd_fake *fake;
	struct blk_desc *desc;
	u8 *image;
	int scenario;

	for (scenario = 0; scenario < 3; scenario++) {
		ut_assertok(rkmtd_create_attach_mtd("slot", &dev));
		ut_assertok(fake_setup(dev));
		plat = dev_get_plat(dev);
		fake = plat->mtd->priv;
		ut_assertok(blk_get_from_parent(dev, &blk));
		desc = dev_get_uclass_plat(blk);
		image = devm_kmalloc(dev, BUF_SIZE, GFP_KERNEL);
		ut_assertnonnull(image);
		fake_image(image, BUF_SIZE);
		if (!scenario)
			/* A bad continuation block must fail BEFORE any erase. */
			fake->bad_blocks = BIT(5);
		else if (scenario == 1)
			/* Zero continuation links must not silently reread old pages. */
			fake->zero_cross_link = true;
		else {
			/* Header requesting more than the 1 MiB slot. */
			rkmtd_rc4(image, 512);
			((struct sector0 *)image)->flash_boot_size = cpu_to_le16(BUF_SIZE / 512);
			rkmtd_rc4(image, 512);
		}
		ut_asserteq(0, blk_dwrite(desc, 64, BUF_SIZE / 512, image));
		ut_asserteq(scenario == 1 ? 4 : 0, fake->erases);
		ut_assert(plat->failed);
		ut_assertok(rkmtd_detach(dev));
		ut_assertok(device_unbind(dev));
	}
	return 0;
}
DM_TEST(dm_test_rkmtd_multiblock_failure, UTF_SCAN_FDT);

/* Reusing the same label should work */
static int dm_test_rkmtd_dup(struct unit_test_state *uts)
{
	static const char label[] = "test";
	struct udevice *dev, *chk;

	/* Create a RKMTD device with label "test" */
	ut_asserteq(0, uclass_id_count(UCLASS_RKMTD));
	ut_assertok(rkmtd_create_device(label, &dev));
	ut_assertok(rkmtd_attach(dev));
	ut_assertok(uclass_first_device_err(UCLASS_RKMTD, &chk));
	ut_asserteq_ptr(chk, dev);
	ut_asserteq(1, uclass_id_count(UCLASS_RKMTD));

	/* Create another device with the same label (should remove old one) */
	ut_assertok(rkmtd_create_device(label, &dev));
	ut_assertok(rkmtd_attach(dev));
	ut_assertok(uclass_first_device_err(UCLASS_RKMTD, &chk));
	ut_asserteq_ptr(chk, dev);

	/* Make sure there is still only one device */
	ut_asserteq(1, uclass_id_count(UCLASS_RKMTD));

	return 0;
}
DM_TEST(dm_test_rkmtd_dup, UTF_SCAN_FDT);

/* Basic test of the 'rkmtd' command */
static int dm_test_rkmtd_cmd(struct unit_test_state *uts)
{
	struct udevice *dev, *blk;
	struct blk_desc *desc;

	/* First check 'rkmtd info' with binding */
	ut_assertok(run_command("rkmtd info", 0));
	ut_assert_nextline("dev       blocks label          ");
	ut_assert_console_end();

	/* Bind device 1 */
	ut_assertok(run_commandf("rkmtd bind test1"));
	ut_assertok(uclass_first_device_err(UCLASS_RKMTD, &dev));
	ut_assertok(blk_get_from_parent(dev, &blk));
	desc = dev_get_uclass_plat(blk);

	ut_assertok(run_command("rkmtd info", 0));
	ut_assert_nextline("dev       blocks label          ");
	ut_assert_nextline("  0         2145 test1          ");
	ut_assert_console_end();

	/* Bind device 2 */
	ut_assertok(run_commandf("rkmtd bind test2"));
	ut_assertok(uclass_next_device_err(&dev));
	ut_assertok(blk_get_from_parent(dev, &blk));
	desc = dev_get_uclass_plat(blk);

	ut_assertok(run_command("rkmtd info", 0));
	ut_assert_nextline("dev       blocks label          ");
	ut_assert_nextline("  0         2145 test1          ");
	ut_assert_nextline("  1         2145 test2          ");
	ut_assert_console_end();

	ut_asserteq(1, run_command("rkmtd info test", 0));
	ut_assert_nextline("No such device 'test'");
	ut_assert_console_end();

	ut_assertok(run_command("rkmtd info test2", 0));
	ut_assert_nextline("dev       blocks label          ");
	ut_assert_nextline("  1         2145 test2          ");
	ut_assert_console_end();

	/* Check 'rkmtd dev' */
	ut_asserteq(1, run_command("rkmtd dev", 0));
	ut_assert_nextline("No current rkmtd device");
	ut_assert_console_end();

	ut_asserteq(1, run_command("rkmtd dev missing", 0));
	ut_assert_nextline("No such device 'missing'");
	ut_assert_console_end();

	ut_assertok(run_command("rkmtd dev test2", 0));
	ut_assert_console_end();

	ut_assertok(run_command("rkmtd dev", 0));
	ut_assert_nextline("Current rkmtd device: 1: test2");
	ut_assert_console_end();

	/* Try a numerical label */
	ut_assertok(run_command("rkmtd dev 0", 0));
	ut_assert_console_end();

	ut_assertok(run_command("rkmtd dev", 0));
	ut_assert_nextline("Current rkmtd device: 0: test1");
	ut_assert_console_end();

	/* Remove one of the bindings */
	ut_assertok(run_commandf("rkmtd unbind test1"));

	/* There should now be no current device */
	ut_asserteq(1, run_command("rkmtd dev", 0));
	ut_assert_nextline("No current rkmtd device");
	ut_assert_console_end();

	ut_assertok(run_command("rkmtd info", 0));
	ut_assert_nextline("dev       blocks label          ");
	ut_assert_nextline("  1         2145 test2          ");
	ut_assert_console_end();

	return 0;
}
DM_TEST(dm_test_rkmtd_cmd, UTF_SCAN_FDT | UTF_CONSOLE);
