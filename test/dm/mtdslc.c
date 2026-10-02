// SPDX-License-Identifier: GPL-2.0+
/* Actual partition/core callbacks on synthetic MLC; no electrical NAND. */
#include <dm.h>
#include <dm/test.h>
#include <linux/mtd/mtd.h>
#include <linux/mtd/partitions.h>
#include <linux/mtd/rawnand.h>
#include <test/test.h>
#include <test/ut.h>

#define PAGE 8192
#define BLOCK (256 * PAGE)
#define PREFIX (16 * BLOCK)

struct slc_fake {
	loff_t addr[8], block_addr, erase_addr;
	u64 erase_len, fail_addr;
	size_t len[8], ooblen[8];
	u32 ooboffs[8];
	u8 first[8];
	int calls, error_call, error, short_call, malformed, bad_error;
	int marked, erased;
};

/* Synthetic scheme, not a claim about the pairing of any physical chip. */
static int slc_page(struct mtd_info *mtd, const struct mtd_pairing_info *info)
{
	struct slc_fake *f = mtd->priv;

	if (f->malformed == 1)
		return -EINVAL;
	if (f->malformed == 2)
		return 0;
	if (f->malformed == 3)
		return 256;
	return info->pair * 2;
}

static const struct mtd_pairing_scheme slc_scheme = {
	.ngroups = 2,
	.get_wunit = slc_page,
};

static int slc_fake_io(struct mtd_info *mtd, loff_t addr,
		       struct mtd_oob_ops *ops, bool read)
{
	struct slc_fake *f = mtd->priv;
	int n = f->calls++;

	if (n >= ARRAY_SIZE(f->addr) || addr < PREFIX || addr >= mtd->size ||
	    ops->len > PAGE - addr % PAGE)
		return -ERANGE;
	f->addr[n] = addr;
	f->len[n] = ops->len;
	f->ooblen[n] = ops->ooblen;
	f->ooboffs[n] = ops->ooboffs;
	if (read) {
		if (ops->datbuf)
			memset(ops->datbuf, (addr / PAGE) & 0xff, ops->len);
		if (ops->oobbuf)
			memset(ops->oobbuf, 0xbb, ops->ooblen);
	} else if (ops->len) {
		f->first[n] = ops->datbuf[0];
	}
	ops->retlen = f->short_call == n + 1 ? 0 : ops->len;
	ops->oobretlen = ops->ooblen;
	if (n + 1 == f->error_call) {
		if (f->error == -EBADMSG)
			mtd->ecc_stats.failed++;
		if (f->error == -EUCLEAN || f->error > 0)
			mtd->ecc_stats.corrected += 7;
		return f->error;
	}
	return 0;
}

static int slc_fake_read(struct mtd_info *m, loff_t a, struct mtd_oob_ops *o)
{
	return slc_fake_io(m, a, o, true);
}

static int slc_fake_write(struct mtd_info *m, loff_t a, struct mtd_oob_ops *o)
{
	return slc_fake_io(m, a, o, false);
}

static int slc_fake_erase(struct mtd_info *mtd, struct erase_info *ei)
{
	struct slc_fake *f = mtd->priv;

	f->erased++;
	f->erase_addr = ei->addr;
	f->erase_len = ei->len;
	ei->fail_addr = f->fail_addr;
	ei->state = f->error ? MTD_ERASE_FAILED : MTD_ERASE_DONE;
	return f->error;
}

static int slc_fake_bad(struct mtd_info *mtd, loff_t addr)
{
	struct slc_fake *f = mtd->priv;

	f->block_addr = addr;
	return f->bad_error;
}

static int slc_fake_mark(struct mtd_info *mtd, loff_t addr)
{
	struct slc_fake *f = mtd->priv;

	f->marked++;
	f->block_addr = addr;
	return f->error;
}

static void slc_master(struct mtd_info *mtd, struct slc_fake *fake)
{
	memset(fake, 0, sizeof(*fake));
	fake->fail_addr = MTD_FAIL_ADDR_UNKNOWN;
	*mtd = (struct mtd_info){
		.name = "slc-master", .type = MTD_MLCNANDFLASH,
		.flags = MTD_CAP_NANDFLASH, .size = 1ULL << 32,
		.erasesize = BLOCK, .writesize = PAGE, .writebufsize = PAGE,
		.oobsize = 744, .oobavail = 26, .ecc_strength = 40,
		.ecc_step_size = 1024, .bitflip_threshold = 30,
		.pairing = &slc_scheme, .priv = fake,
		._read_oob = slc_fake_read, ._write_oob = slc_fake_write,
		._erase = slc_fake_erase, ._block_isbad = slc_fake_bad,
		._block_isreserved = slc_fake_bad, ._block_markbad = slc_fake_mark,
	};
}

static const struct mtd_partition slc_part = {
	.name = "slc-part", .offset = PREFIX, .size = 0xfe000000ULL,
	.add_flags = MTD_SLC_ON_MLC_EMULATION,
};

static int dm_test_mtdslc_io(struct unit_test_state *uts)
{
	struct mtd_info master, *part;
	struct slc_fake f;
	struct mtd_oob_ops ops;
	size_t done;
	u8 *buf = malloc(3 * PAGE), oob[60];

	ut_assertnonnull(buf);
	slc_master(&master, &f);
	ut_assertok(add_mtd_device(&master));
	ut_assertok(add_mtd_partitions(&master, &slc_part, 1));
	part = list_first_entry(&master.partitions, struct mtd_info, node);
	ut_asserteq(MTD_MLCNANDFLASH, part->type);
	ut_asserteq_64(0x7f000000ULL, part->size);
	ut_asserteq(BLOCK / 2, part->erasesize);
	ut_asserteq(PAGE, part->writesize);
	ut_asserteq(0, part->subpage_sft);
	ut_assert(part->flags & MTD_SLC_ON_MLC_EMULATION);
	/* Partial-page read crosses the last lower page and the next block. */
	ut_assertok(mtd_read(part, BLOCK / 2 - 4, PAGE + 8, &done, buf));
	ut_asserteq(PAGE + 8, done);
	ut_asserteq(3, f.calls);
	ut_asserteq_64(PREFIX + 254 * PAGE + PAGE - 4, f.addr[0]);
	ut_asserteq_64(PREFIX + BLOCK, f.addr[1]);
	ut_asserteq_64(PREFIX + BLOCK + 2 * PAGE, f.addr[2]);
	ut_asserteq(254, buf[0]);
	ut_asserteq(0, buf[4]);
	ut_asserteq(2, buf[4 + PAGE]);
	f.calls = 0;
	memset(buf, 0x12, PAGE);
	memset(buf + PAGE, 0x34, PAGE);
	ut_assertok(mtd_write(part, BLOCK / 2 - PAGE, 2 * PAGE, &done, buf));
	ut_asserteq_64(PREFIX + 254 * PAGE, f.addr[0]);
	ut_asserteq_64(PREFIX + BLOCK, f.addr[1]);
	ut_asserteq(0x12, f.first[0]);
	ut_asserteq(0x34, f.first[1]);
	f.calls = 0;
	ops = (struct mtd_oob_ops){ .mode = MTD_OPS_AUTO_OOB,
		.oobbuf = oob, .ooblen = 52, .ooboffs = 5 };
	ut_assertok(mtd_read_oob(part, 0, &ops));
	ut_asserteq(52, ops.oobretlen);
	ut_asserteq(3, f.calls);
	ut_asserteq(21, f.ooblen[0]);
	ut_asserteq(26, f.ooblen[1]);
	ut_asserteq(5, f.ooblen[2]);
	ut_asserteq(5, f.ooboffs[0]);
	ut_asserteq(0, f.ooboffs[1]);
	f.calls = 0;
	ops = (struct mtd_oob_ops){ .mode = MTD_OPS_AUTO_OOB,
		.datbuf = buf, .len = 2 * PAGE, .oobbuf = oob, .ooblen = 52 };
	ut_assertok(mtd_write_oob(part, BLOCK / 2 - PAGE, &ops));
	ut_asserteq(2 * PAGE, ops.retlen);
	ut_asserteq(52, ops.oobretlen);
	ut_asserteq(2, f.calls);
	ut_asserteq_64(PREFIX + 254 * PAGE, f.addr[0]);
	ut_asserteq_64(PREFIX + BLOCK, f.addr[1]);
	ut_asserteq(26, f.ooblen[0]);
	ut_asserteq(26, f.ooblen[1]);
	f.calls = 0;
	ut_assertok(mtd_read(part, part->size - PAGE, PAGE, &done, buf));
	ut_asserteq_64((1ULL << 32) - 2 * PAGE, f.addr[0]);
	f.calls = 0;
	ut_asserteq(-EINVAL, mtd_write(part, 1, PAGE, &done, buf));
	ut_asserteq(-EINVAL, mtd_write(part, 0, PAGE - 1, &done, buf));
	ut_asserteq(-EINVAL, mtd_read(part, part->size - 1, 2, &done, buf));
	ut_asserteq(-EINVAL, mtd_read(part, -1, 2, &done, buf));
	ops = (struct mtd_oob_ops){ .mode = MTD_OPS_AUTO_OOB,
		.oobbuf = oob, .ooblen = 1, .ooboffs = 5 };
	ut_asserteq(-EINVAL, mtd_read_oob(part, part->size, &ops));
	ops.ooblen = 22;
	ut_asserteq(-EINVAL, mtd_read_oob(part, part->size - PAGE, &ops));
	ut_asserteq(0, f.calls);
	ut_assertnull(part->_panic_write);
	ut_assertnull(part->_lock);
	ut_assertok(del_mtd_partitions(&master));
	ut_assertok(del_mtd_device(&master));
	free(buf);
	return 0;
}
DM_TEST(dm_test_mtdslc_io, 0);

static int dm_test_mtdslc_errors(struct unit_test_state *uts)
{
	struct mtd_info master, *part;
	struct slc_fake f;
	u8 *buf = malloc(3 * PAGE);
	size_t done;
	int errors[] = { 35, -EUCLEAN, -EBADMSG, -ETIMEDOUT };
	int i;

	ut_assertnonnull(buf);
	slc_master(&master, &f);
	ut_assertok(add_mtd_device(&master));
	ut_assertok(add_mtd_partitions(&master, &slc_part, 1));
	part = list_first_entry(&master.partitions, struct mtd_info, node);
	for (i = 0; i < ARRAY_SIZE(errors); i++) {
		f.calls = 0;
		f.error_call = 2;
		f.error = errors[i];
		ut_asserteq(i < 2 ? -EUCLEAN : errors[i],
			    mtd_read(part, 0, 3 * PAGE, &done, buf));
		ut_asserteq(i < 2 ? 3 : 2, f.calls);
		ut_asserteq(f.calls * PAGE, done);
	}
	ut_asserteq(14, part->ecc_stats.corrected);
	ut_asserteq(1, part->ecc_stats.failed);
	f.calls = 0;
	f.error_call = 0;
	f.short_call = 2;
	ut_asserteq(-EIO, mtd_read(part, 0, 3 * PAGE, &done, buf));
	ut_asserteq(PAGE, done);
	ut_asserteq(2, f.calls);
	f.calls = 0;
	f.short_call = 0;
	f.error_call = 2;
	f.error = -EIO;
	ut_asserteq(-EIO, mtd_write(part, 0, 3 * PAGE, &done, buf));
	ut_asserteq(2, f.calls);
	ut_assertok(del_mtd_partitions(&master));
	ut_assertok(del_mtd_device(&master));
	free(buf);
	return 0;
}
DM_TEST(dm_test_mtdslc_errors, 0);

static int dm_test_mtdslc_blocks(struct unit_test_state *uts)
{
	struct mtd_info master, *part;
	struct slc_fake f;
	struct erase_info ei = { .addr = BLOCK / 2, .len = BLOCK };

	slc_master(&master, &f);
	ut_assertok(add_mtd_device(&master));
	ut_assertok(add_mtd_partitions(&master, &slc_part, 1));
	part = list_first_entry(&master.partitions, struct mtd_info, node);
	ut_assertok(mtd_erase(part, &ei));
	ut_asserteq_64(PREFIX + BLOCK, f.erase_addr);
	ut_asserteq_64(2 * BLOCK, f.erase_len);
	ut_asserteq_64(BLOCK / 2, ei.addr);
	ut_asserteq_64(BLOCK, ei.len);
	ut_asserteq(MTD_ERASE_DONE, ei.state);
	f.error = -EIO;
	f.fail_addr = PREFIX + 2 * BLOCK;
	ut_asserteq(-EIO, mtd_erase(part, &ei));
	ut_asserteq_64(BLOCK, ei.fail_addr);
	f.error = 0;
	ut_assertok(mtd_block_isbad(part, part->size - PAGE));
	ut_asserteq_64((1ULL << 32) - BLOCK, f.block_addr);
	ut_assertok(mtd_block_isreserved(part, BLOCK / 2));
	ut_asserteq_64(PREFIX + BLOCK, f.block_addr);
	ut_assertok(mtd_block_markbad(part, BLOCK / 2));
	ut_asserteq_64(PREFIX + BLOCK, f.block_addr);
	ut_asserteq(1, part->ecc_stats.badblocks);
	f.error = -EIO;
	ut_asserteq(-EIO, mtd_block_markbad(part, 0));
	ut_asserteq(1, part->ecc_stats.badblocks);
	part->flags &= ~MTD_WRITEABLE;
	ut_asserteq(-EROFS, mtd_erase(part, &ei));
	ut_asserteq(2, f.erased);
	ut_assertok(del_mtd_partitions(&master));
	ut_assertok(del_mtd_device(&master));
	return 0;
}
DM_TEST(dm_test_mtdslc_blocks, 0);

static int dm_test_mtdslc_reject(struct unit_test_state *uts)
{
	struct mtd_info master;
	struct slc_fake f;
	struct mtd_partition p;
	int i;

	for (i = 0; i < 9; i++) {
		slc_master(&master, &f);
		p = slc_part;
		ut_assertok(add_mtd_device(&master));
		if (i == 0)
			master.pairing = NULL;
		if (i == 1)
			master.type = MTD_NANDFLASH;
		if (i >= 2 && i <= 4)
			f.malformed = i - 1;
		if (i == 5)
			p.offset++;
		if (i == 6)
			p.size--;
		if (i == 7)
			p.size = master.size;
		if (i == 8)
			f.bad_error = -ETIMEDOUT;
		ut_asserteq(i == 8 ? -ETIMEDOUT : -EINVAL, add_mtd_partitions(&master, &p, 1));
		ut_assert(list_empty(&master.partitions));
		ut_asserteq(0, f.calls);
		ut_asserteq(0, f.erased);
		ut_assertok(del_mtd_device(&master));
	}
	slc_master(&master, &f);
	master.flags |= MTD_SLC_ON_MLC_EMULATION;
	ut_asserteq(-EINVAL, add_mtd_device(&master));
	return 0;
}
DM_TEST(dm_test_mtdslc_reject, 0);

static int dm_test_mtdslc_partitions(struct unit_test_state *uts)
{
	struct mtd_info master, *part, *next;
	struct udevice controller = { 0 };
	struct slc_fake f;
	struct mtd_partition parts[2] = {
		{ .name = "slc-small", .offset = PREFIX, .size = 2 * BLOCK,
		  .add_flags = MTD_SLC_ON_MLC_EMULATION },
		{ .name = "following", .offset = MTDPART_OFS_APPEND, .size = BLOCK },
	};

	slc_master(&master, &f);
	ut_assertok(add_mtd_device(&master));
	ut_assertok(add_mtd_partitions(&master, parts, 2));
	part = list_first_entry(&master.partitions, struct mtd_info, node);
	next = list_last_entry(&master.partitions, struct mtd_info, node);
	ut_asserteq_64(BLOCK, part->size);
	ut_asserteq_64(PREFIX + 2 * BLOCK, next->offset);
	ut_asserteq(BLOCK, next->erasesize);
	ut_asserteq(0, next->flags & MTD_SLC_ON_MLC_EMULATION);
	ut_asserteq(-EINVAL, add_mtd_partitions(part, parts, 1));
	ut_assertok(del_mtd_partitions(&master));
	ut_assertok(del_mtd_device(&master));
	slc_master(&master, &f);
	master.flash_node = ofnode_path("/mtd-slc-test");
	ut_assert(ofnode_valid(master.flash_node));
	ut_assertok(add_mtd_device(&master));
	ut_assertok(add_mtd_partitions_of(&master));
	ut_assert(!list_empty(&master.partitions));
	part = list_first_entry(&master.partitions, struct mtd_info, node);
	ut_asserteq_str("slc-dt", part->name);
	ut_asserteq_64(PREFIX, part->offset);
	ut_asserteq_64(BLOCK, part->size);
	ut_assert(part->flags & MTD_SLC_ON_MLC_EMULATION);
	ut_asserteq(0, part->flags & MTD_WRITEABLE);
	ut_assertok(del_mtd_partitions(&master));
	/* A controller device must not hide the NAND chip's partition node. */
	master.dev = &controller;
	ut_assertok(add_mtd_partitions_of(&master));
	ut_assert(!list_empty(&master.partitions));
	part = list_first_entry(&master.partitions, struct mtd_info, node);
	ut_asserteq_str("slc-dt", part->name);
	ut_assertok(del_mtd_partitions(&master));
	ut_assertok(del_mtd_device(&master));
	return 0;
}
DM_TEST(dm_test_mtdslc_partitions, UTF_SCAN_FDT);

#if CONFIG_IS_ENABLED(MTD_RAW_NAND)
static int dm_test_mtdslc_micron(struct unit_test_state *uts)
{
	static const u8 id[] = { 0x2c, 0x44, 0x44, 0x4b, 0xa9, 0x00 };
	struct nand_chip chip = {};
	struct mtd_info *mtd = nand_to_mtd(&chip), *part;
	struct mtd_pairing_info info = {};
	struct slc_fake f;
	u8 buf[4];
	size_t done;
	int i, page;

	for (i = 0; i < 11; i++) {
		slc_master(mtd, &f);
		mtd->pairing = NULL;
		chip.bits_per_cell = 2;
		chip.chipsize = 0x100000000ULL;
		memcpy(chip.id.data, id, sizeof(id));
		if (i < 6)
			chip.id.data[i] ^= 1;
		if (i == 6)
			chip.bits_per_cell = 1;
		if (i == 7)
			mtd->writesize /= 2;
		if (i == 8)
			mtd->oobsize--;
		if (i == 9)
			mtd->erasesize /= 2;
		if (i == 10)
			chip.chipsize /= 2;
		ut_assertok(micron_nand_manuf_ops.init(&chip));
		ut_assertnull(mtd->pairing);
	}
	slc_master(mtd, &f);
	chip.bits_per_cell = 2;
	chip.chipsize = 0x100000000ULL;
	/* nand_detect() calls manufacturer init before total MTD size is set. */
	mtd->size = 0;
	memcpy(chip.id.data, id, sizeof(id));
	ut_assertok(micron_nand_manuf_ops.init(&chip));
	mtd->size = chip.chipsize;
	ut_assertnonnull(mtd->pairing);
	ut_asserteq(2, mtd->pairing->ngroups);
	/* Type-3 sequence: 0..5, then pairs 8/9, 12/13, ... 248/249. */
	for (page = 0; page < 250; page++) {
		if (page >= 6 && (page < 8 || page % 4 >= 2))
			continue;
		ut_asserteq(page, mtd->pairing->get_wunit(mtd, &info));
		info.pair++;
	}
	ut_asserteq(128, info.pair);
	ut_asserteq(-EINVAL, mtd->pairing->get_wunit(mtd, &info));
	info.pair = -1;
	ut_asserteq(-EINVAL, mtd->pairing->get_wunit(mtd, &info));
	info.pair = 0;
	info.group = 1;
	ut_asserteq(-EOPNOTSUPP, mtd->pairing->get_wunit(mtd, &info));
	ut_assertnull(mtd->pairing->get_info);
	ut_assertok(add_mtd_device(mtd));
	ut_assertok(add_mtd_partitions(mtd, &slc_part, 1));
	part = list_first_entry(&mtd->partitions, struct mtd_info, node);
	ut_assertok(mtd_read(part, BLOCK / 2 - 2, sizeof(buf), &done, buf));
	ut_asserteq_64(PREFIX + 249 * PAGE + PAGE - 2, f.addr[0]);
	ut_asserteq_64(PREFIX + BLOCK, f.addr[1]);
	ut_assertok(del_mtd_partitions(mtd));
	ut_assertok(del_mtd_device(mtd));
	return 0;
}
DM_TEST(dm_test_mtdslc_micron, 0);
#endif
