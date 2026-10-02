// SPDX-License-Identifier: GPL-2.0+
/* Exercise the real flash-BBT scanner/updater, with only media I/O faked. */
#include <dm.h>
#include <dm/test.h>
#include <linux/mtd/rawnand.h>
#include <malloc.h>
#include <test/test.h>
#include <test/ut.h>

#define BBT_PAGE 8192
#define BBT_BLOCK 0x200000
#define BBT_FIRST 2044

struct bbt_fake {
	struct nand_chip chip;
	struct nand_bbt_descr primary, mirror, marker;
	u8 page[4][BBT_PAGE];
	int writes, erases, error, error_block, short_read, write_error;
	int marker_reads;
	bool body_only;
};

static struct bbt_fake *bbt_fake(struct mtd_info *mtd)
{
	return container_of(mtd_to_nand(mtd), struct bbt_fake, chip);
}

static int bbt_read(struct mtd_info *mtd, loff_t from, size_t len,
		    size_t *retlen, u_char *buf)
{
	struct bbt_fake *f = bbt_fake(mtd);
	int block = from / BBT_BLOCK - BBT_FIRST;
	int col = from % BBT_BLOCK;

	if (block < 0 || block >= 4 || col + len > BBT_PAGE)
		return -ERANGE;
	memcpy(buf, f->page[block] + col, len);
	*retlen = f->short_read ? len - 1 : len;
	if (block == f->error_block && (!f->body_only || col))
		return f->error;
	return 0;
}

static int bbt_write(struct mtd_info *mtd, loff_t to, struct mtd_oob_ops *ops)
{
	struct bbt_fake *f = bbt_fake(mtd);
	int block = to / BBT_BLOCK - BBT_FIRST;

	if (block < 0 || block >= 4 || to % BBT_BLOCK ||
	    ops->len != BBT_PAGE || ops->oobbuf)
		return -ERANGE;
	f->writes++;
	if (f->write_error)
		return f->write_error;
	memcpy(f->page[block], ops->datbuf, BBT_PAGE);
	ops->retlen = ops->len;
	return 0;
}

static int bbt_erase(struct mtd_info *mtd, int page)
{
	struct bbt_fake *f = bbt_fake(mtd);
	int block = page / 256 - BBT_FIRST;

	if (block < 0 || block >= 4 || page % 256)
		return NAND_STATUS_FAIL;
	f->erases++;
	memset(f->page[block], 0xff, BBT_PAGE);
	return 0;
}

static void bbt_select(struct mtd_info *mtd, int chip)
{
}

static int bbt_marker(struct mtd_info *mtd, loff_t ofs)
{
	bbt_fake(mtd)->marker_reads++;
	return -EPERM;
}

static void bbt_init(struct bbt_fake *f)
{
	static u8 primary[] = { 'B', 'b', 't', '0' };
	static u8 mirror[] = { '1', 't', 'b', 'B' };
	struct nand_chip *chip = &f->chip;
	struct mtd_info *mtd = nand_to_mtd(chip);

	memset(f, 0, sizeof(*f));
	memset(f->page, 0xff, sizeof(f->page));
	chip->numchips = 1;
	chip->chipsize = 0x100000000ULL;
	chip->page_shift = 13;
	chip->phys_erase_shift = chip->bbt_erase_shift = 21;
	chip->chip_shift = 32;
	chip->pagemask = (1 << 19) - 1;
	chip->pagebuf = -1;
	chip->options = NAND_SKIP_BBTSCAN | NAND_BROKEN_XD;
	chip->bbt_options = NAND_BBT_USE_FLASH | NAND_BBT_NO_OOB |
		NAND_BBT_NO_OOB_BBM | NAND_BBT_LOAD_ONLY;
	chip->select_chip = bbt_select;
	chip->block_bad = bbt_marker;
	chip->erase = bbt_erase;
	f->primary.options = NAND_BBT_LASTBLOCK | NAND_BBT_WRITE | NAND_BBT_2BIT |
		NAND_BBT_VERSION | NAND_BBT_PERCHIP | NAND_BBT_NO_OOB;
	f->primary.len = f->primary.veroffs = 4;
	f->primary.maxblocks = 4;
	f->mirror = f->primary;
	f->primary.pattern = primary;
	f->mirror.pattern = mirror;
	chip->bbt_td = &f->primary;
	chip->bbt_md = &f->mirror;
	chip->badblock_pattern = &f->marker;
	mtd->size = chip->chipsize;
	mtd->writesize = BBT_PAGE;
	mtd->erasesize = BBT_BLOCK;
	mtd->oobsize = 744;
	mtd->flags = MTD_CAP_NANDFLASH;
	mtd->ecc_strength = 40;
	mtd->bitflip_threshold = 30;
	mtd->_read = bbt_read;
	mtd->_write_oob = bbt_write;
}

static void bbt_seed(struct bbt_fake *f)
{
	memcpy(f->page[3], "Bbt0\x01", 5);
	memcpy(f->page[2], "1tbB\x01", 5);
	/* Factory-bad block 17, worn block 20, other blocks good. */
	f->page[3][5 + 17 / 4] &= ~(3 << ((17 % 4) * 2));
	f->page[3][5 + 20 / 4] &= ~1;
	memcpy(f->page[2] + 5, f->page[3] + 5, 512);
}

static int dm_test_nand_bbt_load_only(struct unit_test_state *uts)
{
	struct bbt_fake *f = calloc(1, sizeof(*f));
	struct mtd_info *mtd;
	int i;

	ut_assertnonnull(f);
	bbt_init(f);
	mtd = nand_to_mtd(&f->chip);
	/* LOAD_ONLY overrides even a descriptor otherwise allowed to create. */
	f->primary.options |= NAND_BBT_CREATE;
	ut_asserteq(-ENODATA, nand_default_bbt(mtd));
	ut_assertnull(f->chip.bbt);
	ut_asserteq(0, f->writes + f->erases);
	bbt_seed(f);
	ut_assertok(nand_default_bbt(mtd));
	ut_asserteq(1, nand_isbad_bbt(mtd, 17ULL * BBT_BLOCK, 0));
	ut_asserteq(1, nand_isbad_bbt(mtd, 20ULL * BBT_BLOCK, 0));
	ut_asserteq(0, nand_isbad_bbt(mtd, 18ULL * BBT_BLOCK, 0));
	for (i = BBT_FIRST; i < BBT_FIRST + 4; i++)
		ut_asserteq(2, nand_isbad_bbt(mtd, (loff_t)i * BBT_BLOCK, 0));
	ut_asserteq(-EROFS, nand_markbad_bbt(mtd, 19ULL * BBT_BLOCK));
	ut_asserteq(0, nand_isbad_bbt(mtd, 19ULL * BBT_BLOCK, 0));
	ut_asserteq(0, f->writes + f->erases);
	ut_asserteq(0, f->marker_reads);
	kfree(f->chip.bbt);
	free(f);
	return 0;
}
DM_TEST(dm_test_nand_bbt_load_only, 0);

static int dm_test_nand_bbt_errors(struct unit_test_state *uts)
{
	struct bbt_fake *f = calloc(1, sizeof(*f));
	struct mtd_info *mtd;
	int test, ret;

	ut_assertnonnull(f);
	for (test = 0; test < 7; test++) {
		bbt_init(f);
		mtd = nand_to_mtd(&f->chip);
		bbt_seed(f);
		f->error_block = 3;
		f->error = test < 2 ? -EBADMSG : test == 2 ? 35 : -ETIMEDOUT;
		f->body_only = test == 1 || test == 4;
		if (test == 5) {
			f->error = 0;
			f->short_read = 1;
		}
		if (test == 6) {
			memset(f->page[2], 0xff, BBT_PAGE);
			f->error = -EBADMSG;
		}
		ret = nand_default_bbt(mtd);
		ut_asserteq(test < 3 ? 0 : test == 5 ? -EIO :
			   test == 6 ? -ENODATA : -ETIMEDOUT, ret);
		if (!ret) {
			ut_asserteq(1, nand_isbad_bbt(mtd, 17ULL * BBT_BLOCK, 0));
			kfree(f->chip.bbt);
		} else {
			ut_assertnull(f->chip.bbt);
		}
		ut_asserteq(0, f->writes + f->erases);
		ut_asserteq(0, f->marker_reads);
	}
	free(f);
	return 0;
}
DM_TEST(dm_test_nand_bbt_errors, 0);

static int dm_test_nand_bbt_persist(struct unit_test_state *uts)
{
	struct bbt_fake *f = calloc(1, sizeof(*f));
	struct mtd_info *mtd;

	ut_assertnonnull(f);
	bbt_init(f);
	mtd = nand_to_mtd(&f->chip);
	bbt_seed(f);
	/* Version zero is newer than 255; preserve wrapping order on update. */
	f->page[3][4] = 0;
	f->page[2][4] = 255;
	ut_assertok(nand_default_bbt(mtd));
	ut_asserteq(0, f->writes + f->erases);
	f->chip.bbt_options &= ~NAND_BBT_LOAD_ONLY;
	ut_assertok(nand_markbad_bbt(mtd, 19ULL * BBT_BLOCK));
	ut_asserteq(2, f->writes);
	ut_asserteq(2, f->erases);
	ut_asserteq(1, f->page[3][4]);
	ut_asserteq(1, f->page[2][4]);
	kfree(f->chip.bbt);
	f->chip.bbt = NULL;
	f->chip.bbt_options |= NAND_BBT_LOAD_ONLY;
	ut_assertok(nand_default_bbt(mtd));
	ut_asserteq(1, nand_isbad_bbt(mtd, 17ULL * BBT_BLOCK, 0));
	ut_asserteq(1, nand_isbad_bbt(mtd, 19ULL * BBT_BLOCK, 0));
	ut_asserteq(1, nand_isbad_bbt(mtd, 20ULL * BBT_BLOCK, 0));
	f->chip.bbt_options &= ~NAND_BBT_LOAD_ONLY;
	f->write_error = -EIO;
	ut_asserteq(-EIO, nand_markbad_bbt(mtd, 21ULL * BBT_BLOCK));
	ut_asserteq(3, f->writes);
	ut_asserteq(3, f->erases);
	/* The previous mirror survives a failed primary update. */
	ut_asserteq_mem("1tbB\x01", f->page[2], 5);
	kfree(f->chip.bbt);
	free(f);
	return 0;
}
DM_TEST(dm_test_nand_bbt_persist, 0);
