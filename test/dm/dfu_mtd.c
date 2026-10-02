// SPDX-License-Identifier: GPL-2.0+
/* Exercise DFU through the real MTD partition/core callbacks. */
#include <dfu.h>
#include <dm.h>
#include <dm/test.h>
#include <mtd.h>
#include <linux/mtd/mtd.h>
#include <linux/mtd/partitions.h>
#include <test/test.h>
#include <test/ut.h>

#define PAGE_SIZE_TEST 512
#define BLOCK_SIZE_TEST 4096
#define DATA_START (2 * BLOCK_SIZE_TEST)
#define DATA_SIZE (4 * BLOCK_SIZE_TEST)

struct dfu_mtd_test {
	struct mtd_info master;
	loff_t io_addr[32];
	unsigned int io_count, erase_mask, bad_mask, marks;
	int io_error, bad_error, erase_error, mark_error, unlock_error;
	bool short_io, erase_failed;
};

/* Synthetic lower-page map; no chip-specific logic in the DFU backend. */
static int dfu_mtd_pairing(struct mtd_info *mtd,
			   const struct mtd_pairing_info *info)
{
	return info->pair * 2;
}

static const struct mtd_pairing_scheme dfu_mtd_scheme = {
	.ngroups = 2,
	.get_wunit = dfu_mtd_pairing,
};

static int dfu_mtd_fake_io(struct mtd_info *mtd, loff_t addr,
			   struct mtd_oob_ops *ops)
{
	struct dfu_mtd_test *test = mtd->priv;

	if (test->io_count >= ARRAY_SIZE(test->io_addr))
		return -EOVERFLOW;
	test->io_addr[test->io_count++] = addr;
	ops->retlen = test->short_io ? 0 : ops->len;
	return test->io_error;
}

static int dfu_mtd_fake_bad(struct mtd_info *mtd, loff_t addr)
{
	struct dfu_mtd_test *test = mtd->priv;

	return test->bad_error ?: !!(test->bad_mask & BIT(addr / BLOCK_SIZE_TEST));
}

static int dfu_mtd_fake_markbad(struct mtd_info *mtd, loff_t addr)
{
	struct dfu_mtd_test *test = mtd->priv;

	test->marks++;
	if (test->mark_error)
		return test->mark_error;
	test->bad_mask |= BIT(addr / BLOCK_SIZE_TEST);
	return 0;
}

static int dfu_mtd_fake_erase(struct mtd_info *mtd, struct erase_info *erase)
{
	struct dfu_mtd_test *test = mtd->priv;

	if (erase->len != BLOCK_SIZE_TEST || erase->addr % BLOCK_SIZE_TEST)
		return -EINVAL;
	test->erase_mask |= BIT(erase->addr / BLOCK_SIZE_TEST);
	erase->state = test->erase_failed ? MTD_ERASE_FAILED : MTD_ERASE_DONE;
	return test->erase_error;
}

static int dfu_mtd_fake_unlock(struct mtd_info *mtd, loff_t addr, u64 len)
{
	struct dfu_mtd_test *test = mtd->priv;

	return test->unlock_error;
}

static const struct mtd_partition dfu_mtd_parts[] = {
	{ .name = "dfu-ro", .offset = 0, .size = DATA_START,
	  .mask_flags = MTD_WRITEABLE },
	{ .name = "dfu-data", .offset = DATA_START, .size = DATA_SIZE,
	  .add_flags = MTD_SLC_ON_MLC_EMULATION },
	{ .name = "dfu-linear", .offset = DATA_START + DATA_SIZE,
	  .size = 2 * BLOCK_SIZE_TEST },
};

static int dfu_mtd_test_init(struct unit_test_state *uts,
			     struct dfu_mtd_test *test)
{
	ut_assertok(mtd_probe_devices());
	memset(test, 0, sizeof(*test));
	test->master = (struct mtd_info) {
		.name = "dfu-test-nand", .type = MTD_MLCNANDFLASH,
		.flags = MTD_CAP_NANDFLASH, .size = 8 * BLOCK_SIZE_TEST,
		.erasesize = BLOCK_SIZE_TEST, .writesize = PAGE_SIZE_TEST,
		.writebufsize = PAGE_SIZE_TEST, .oobsize = 16, .oobavail = 8,
		.ecc_strength = 8, .ecc_step_size = PAGE_SIZE_TEST,
		.bitflip_threshold = 6, .pairing = &dfu_mtd_scheme, .priv = test,
		._read_oob = dfu_mtd_fake_io, ._write_oob = dfu_mtd_fake_io,
		._erase = dfu_mtd_fake_erase, ._block_isbad = dfu_mtd_fake_bad,
		._block_markbad = dfu_mtd_fake_markbad,
		._unlock = dfu_mtd_fake_unlock,
	};
	ut_assertok(add_mtd_device(&test->master));
	ut_assertok(add_mtd_partitions(&test->master, dfu_mtd_parts,
				     ARRAY_SIZE(dfu_mtd_parts)));
	/* These synthetic partitions have no DT/mtdparts source to reparse. */
	mtd_dev_list_updated();
	return 0;
}

static int dfu_mtd_test_cleanup(struct unit_test_state *uts,
				struct dfu_mtd_test *test, struct dfu_entity *dfu)
{
	if (dfu->free_entity)
		dfu->free_entity(dfu);
	dfu_free_buf();
	ut_assertok(del_mtd_partitions(&test->master));
	ut_asserteq(0, test->master.usecount);
	ut_assertok(del_mtd_device(&test->master));
	return 0;
}

static int dm_test_dfu_mtd_partition(struct unit_test_state *uts)
{
	struct dfu_mtd_test test;
	struct dfu_entity dfu = {};
	char *args[2] = { "partubi", "2" };
	u8 buf[2 * PAGE_SIZE_TEST] = { 0x12 };
	u64 size;
	long len = sizeof(buf);

	ut_assertok(dfu_mtd_test_init(uts, &test));
	ut_assertok(dfu_fill_entity_mtd(&dfu, test.master.name, args, 2));
	ut_asserteq_ptr(&test.master, dfu.data.mtd.info->parent);
	ut_asserteq_str("dfu-data", dfu.data.mtd.info->name);
	ut_asserteq(1, dfu.data.mtd.info->usecount);
	ut_asserteq_64(0, dfu.data.mtd.start);
	ut_asserteq(DATA_SIZE / 2, dfu.data.mtd.size);
	ut_asserteq(BLOCK_SIZE_TEST / 2, dfu.max_buf_size);
	ut_asserteq(1, dfu.data.mtd.ubi);
	ut_assertok(dfu.get_medium_size(&dfu, &size));
	ut_asserteq_64(DATA_SIZE / 2, size);
	ut_assertok(dfu.write_medium(&dfu, 0, buf, &len));
	ut_asserteq(BIT(2), test.erase_mask);
	ut_asserteq(2, test.io_count);
	ut_asserteq_64(DATA_START, test.io_addr[0]);
	ut_asserteq_64(DATA_START + 2 * PAGE_SIZE_TEST, test.io_addr[1]);
	ut_assertok(dfu.read_medium(&dfu, BLOCK_SIZE_TEST / 2, buf, &len));
	ut_asserteq_64(DATA_START + BLOCK_SIZE_TEST, test.io_addr[2]);
	ut_asserteq_64(DATA_START + BLOCK_SIZE_TEST + 2 * PAGE_SIZE_TEST,
		      test.io_addr[3]);
	return dfu_mtd_test_cleanup(uts, &test, &dfu);
}
DM_TEST(dm_test_dfu_mtd_partition, 0);

static int dm_test_dfu_mtd_raw_and_buffers(struct unit_test_state *uts)
{
	struct dfu_mtd_test test;
	struct dfu_entity raw = {}, part = {};
	char *args[3] = { "raw", "1000", "2000" };
	char *part_args[2] = { "part", "2" };
	u8 buf[PAGE_SIZE_TEST] = { 0x34 };
	u64 size;
	long len = sizeof(buf);

	ut_assertok(dfu_mtd_test_init(uts, &test));
	ut_assertok(dfu_fill_entity_mtd(&raw, test.master.name, args, 3));
	ut_asserteq_ptr(&test.master, raw.data.mtd.info);
	ut_asserteq_64(0x1000, raw.data.mtd.start);
	ut_assertok(raw.get_medium_size(&raw, &size));
	ut_asserteq_64(0x2000, size);
	ut_assertok(raw.write_medium(&raw, 0, buf, &len));
	ut_asserteq_64(0x1000, test.io_addr[0]);
	ut_assertnonnull(dfu_get_buf(&raw));
	ut_asserteq(BLOCK_SIZE_TEST, dfu_get_buf_size());
	ut_assertok(dfu_fill_entity_mtd(&part, test.master.name, part_args, 2));
	ut_assertnonnull(dfu_get_buf(&part));
	ut_asserteq(BLOCK_SIZE_TEST / 2, dfu_get_buf_size());
	part.free_entity(&part);
	ut_assertnonnull(dfu_get_buf(&raw));
	ut_asserteq(BLOCK_SIZE_TEST, dfu_get_buf_size());
	/* An ordinary partition must still translate its linear offset once. */
	part_args[1] = "3";
	ut_assertok(dfu_fill_entity_mtd(&part, test.master.name, part_args, 2));
	ut_assertok(part.write_medium(&part, 0, buf, &len));
	ut_asserteq_64(DATA_START + DATA_SIZE, test.io_addr[1]);
	part.free_entity(&part);
	return dfu_mtd_test_cleanup(uts, &test, &raw);
}
DM_TEST(dm_test_dfu_mtd_raw_and_buffers, 0);

static int dm_test_dfu_mtd_invalid_and_readonly(struct unit_test_state *uts)
{
	struct dfu_mtd_test test;
	struct dfu_entity dfu = {};
	char *invalid[][3] = {
		{ "part", "0" }, { "part", "4" }, { "part", "" },
		{ "raw", "1", "1000" }, { "raw", "0", "1" },
		{ "raw", "8000", "1000" }, { "raw", "7000", "2000" },
		{ "raw", "100000000", "1000" }, { "raw", "0", "0" },
	};
	char *args[2] = { "part", "1" };
	u8 buf[PAGE_SIZE_TEST] = { 1 };
	long len = sizeof(buf);
	int i;

	ut_assertok(dfu_mtd_test_init(uts, &test));
	for (i = 0; i < ARRAY_SIZE(invalid); i++) {
		ut_assert(dfu_fill_entity_mtd(&dfu, test.master.name, invalid[i],
					     invalid[i][2] ? 3 : 2) < 0);
		ut_asserteq(0, test.master.usecount);
		ut_assertnull(dfu.free_entity);
	}
	ut_assertok(dfu_fill_entity_mtd(&dfu, test.master.name, args, 2));
	ut_asserteq(-EROFS, dfu.write_medium(&dfu, 0, buf, &len));
	ut_asserteq(0, test.erase_mask);
	ut_asserteq(0, test.io_count);
	return dfu_mtd_test_cleanup(uts, &test, &dfu);
}
DM_TEST(dm_test_dfu_mtd_invalid_and_readonly, 0);

static int dm_test_dfu_mtd_io_errors(struct unit_test_state *uts)
{
	struct dfu_mtd_test test;
	struct dfu_entity dfu = {};
	char *args[2] = { "partubi", "2" };
	u8 buf[PAGE_SIZE_TEST] = { 1 };
	long len = sizeof(buf);

	ut_assertok(dfu_mtd_test_init(uts, &test));
	ut_assertok(dfu_fill_entity_mtd(&dfu, test.master.name, args, 2));
	ut_asserteq(-EINVAL, dfu.write_medium(&dfu, 1, buf, &len));
	len--;
	ut_asserteq(-EINVAL, dfu.write_medium(&dfu, 0, buf, &len));
	len = DATA_SIZE;
	ut_asserteq(-ENOSPC, dfu.write_medium(&dfu, 0, buf, &len));
	ut_asserteq(0, test.erase_mask);
	len = sizeof(buf);
	test.bad_error = -ETIMEDOUT;
	ut_asserteq(-ETIMEDOUT, dfu.write_medium(&dfu, 0, buf, &len));
	ut_asserteq(-ETIMEDOUT, dfu.read_medium(&dfu, 0, buf, &len));
	ut_asserteq(0, test.io_count);
	test.bad_error = 0;
	test.io_error = 6; /* MTD converts the corrected-bit warning to EUCLEAN. */
	ut_assertok(dfu.read_medium(&dfu, 0, buf, &len));
	test.io_error = -EBADMSG;
	ut_asserteq(-EBADMSG, dfu.read_medium(&dfu, 0, buf, &len));
	test.io_error = -ETIMEDOUT;
	ut_asserteq(-ETIMEDOUT, dfu.write_medium(&dfu, 0, buf, &len));
	test.io_error = 0;
	test.short_io = true;
	ut_asserteq(-EIO, dfu.read_medium(&dfu, 0, buf, &len));
	ut_asserteq(-EIO, dfu.write_medium(&dfu, 0, buf, &len));
	return dfu_mtd_test_cleanup(uts, &test, &dfu);
}
DM_TEST(dm_test_dfu_mtd_io_errors, 0);

static int dm_test_dfu_mtd_tail(struct unit_test_state *uts)
{
	struct dfu_mtd_test test;
	struct dfu_entity dfu = {};
	char *args[2] = { "partubi", "2" };
	u8 buf[PAGE_SIZE_TEST];
	long len = sizeof(buf);

	ut_assertok(dfu_mtd_test_init(uts, &test));
	ut_assertok(dfu_fill_entity_mtd(&dfu, test.master.name, args, 2));
	test.bad_mask = BIT(2) | BIT(4);
	memset(buf, 0xff, sizeof(buf));
	ut_assertok(dfu.write_medium(&dfu, 0, buf, &len));
	ut_asserteq(BIT(3), test.erase_mask);
	ut_asserteq(0, test.io_count); /* Erased pages must not be programmed. */
	ut_asserteq_64(BLOCK_SIZE_TEST / 2, dfu.bad_skip);
	dfu.offset = len;
	ut_assertok(dfu.flush_medium(&dfu));
	ut_asserteq(BIT(3) | BIT(5), test.erase_mask);
	ut_asserteq(0, test.marks);
	test.erase_mask = 0;
	dfu.offset = DATA_SIZE / 2 - dfu.bad_skip;
	ut_assertok(dfu.flush_medium(&dfu));
	ut_asserteq(0, test.erase_mask);
	dfu.offset++;
	ut_asserteq(-ENOSPC, dfu.flush_medium(&dfu));
	ut_asserteq(0, test.erase_mask);
	return dfu_mtd_test_cleanup(uts, &test, &dfu);
}
DM_TEST(dm_test_dfu_mtd_tail, 0);

static int dm_test_dfu_mtd_erase_errors(struct unit_test_state *uts)
{
	struct dfu_mtd_test test;
	struct dfu_entity dfu = {};
	char *args[2] = { "partubi", "2" };
	char *raw_args[3] = { "raw", "1000", "1000" };
	u8 buf[PAGE_SIZE_TEST] = { 1 };
	long len = sizeof(buf);

	ut_assertok(dfu_mtd_test_init(uts, &test));
	ut_assertok(dfu_fill_entity_mtd(&dfu, test.master.name, args, 2));
	test.bad_error = -ETIMEDOUT;
	ut_asserteq(-ETIMEDOUT, dfu.flush_medium(&dfu));
	ut_asserteq(0, test.erase_mask);
	test.bad_error = 0;
	test.erase_error = -ETIMEDOUT;
	ut_asserteq(-ETIMEDOUT, dfu.flush_medium(&dfu));
	ut_asserteq(-ETIMEDOUT, dfu.write_medium(&dfu, 0, buf, &len));
	test.erase_error = -EIO;
	ut_asserteq(-EIO, dfu.flush_medium(&dfu));
	ut_asserteq(0, test.marks);
	test.mark_error = -EROFS;
	ut_asserteq(-EROFS, dfu.write_medium(&dfu, 0, buf, &len));
	test.erase_error = 0;
	test.erase_failed = true;
	ut_asserteq(-EIO, dfu.flush_medium(&dfu));
	dfu.free_entity(&dfu);
	ut_assertok(dfu_fill_entity_mtd(&dfu, test.master.name, raw_args, 3));
	test.unlock_error = -EACCES;
	test.erase_mask = 0;
	ut_asserteq(-EACCES, dfu.write_medium(&dfu, 0, buf, &len));
	ut_asserteq(0, test.erase_mask);
	return dfu_mtd_test_cleanup(uts, &test, &dfu);
}
DM_TEST(dm_test_dfu_mtd_erase_errors, 0);

static int dm_test_dfu_mtd_download(struct unit_test_state *uts)
{
	struct dfu_mtd_test test;
	struct dfu_entity dfu = {};
	char *args[2] = { "partubi", "2" };
	u8 image[BLOCK_SIZE_TEST];
	unsigned int i, sequence = 0;

	ut_assertok(dfu_mtd_test_init(uts, &test));
	ut_assertok(dfu_fill_entity_mtd(&dfu, test.master.name, args, 2));
	test.bad_mask = BIT(2);
	memset(image, 0x21, sizeof(image));
	memset(image + BLOCK_SIZE_TEST / 2, 0xff, BLOCK_SIZE_TEST / 2);
	/* The host submits chunks, not an entire NAND image in RAM. */
	for (i = 0; i < sizeof(image); i += PAGE_SIZE_TEST)
		ut_assertok(dfu_write(&dfu, image + i, PAGE_SIZE_TEST,
				      sequence++));
	ut_assertok(dfu_flush(&dfu, NULL, 0, sequence));
	ut_asserteq(BIT(3) | BIT(4) | BIT(5), test.erase_mask);
	ut_asserteq(4, test.io_count);
	for (i = 0; i < test.io_count; i++)
		ut_asserteq_64(3 * BLOCK_SIZE_TEST + 2 * i * PAGE_SIZE_TEST,
			      test.io_addr[i]);
	ut_asserteq(0, test.marks);
	ut_asserteq(0, dfu.inited);
	return dfu_mtd_test_cleanup(uts, &test, &dfu);
}
DM_TEST(dm_test_dfu_mtd_download, 0);

static int dm_test_dfu_mtd_nor(struct unit_test_state *uts)
{
	struct dfu_mtd_test test;
	struct dfu_entity dfu = {};
	char *args[3] = { "raw", "1000", "1000" };
	u8 buf[17] = { 1 };
	long len = sizeof(buf);

	ut_assertok(dfu_mtd_test_init(uts, &test));
	test.master.type = MTD_NORFLASH;
	test.master.writesize = 1;
	ut_assertok(dfu_fill_entity_mtd(&dfu, test.master.name, args, 3));
	ut_assertok(dfu.write_medium(&dfu, 0, buf, &len));
	ut_asserteq(BIT(1), test.erase_mask);
	ut_asserteq(1, test.io_count);
	ut_asserteq_64(BLOCK_SIZE_TEST, test.io_addr[0]);
	return dfu_mtd_test_cleanup(uts, &test, &dfu);
}
DM_TEST(dm_test_dfu_mtd_nor, 0);
