// SPDX-License-Identifier: GPL-2.0+
/*
 * SLC-on-MLC partitions: expose pairing group zero, never the upper pages.
 * Follows Linux's MTD_SLC_ON_MLC_EMULATION addressing contract, adapted to
 * U-Boot's partition callbacks and synchronous erase_info API.
 */
#include <linux/mtd/mtd.h>
#include "mtdcore.h"

static loff_t slc_block_offset(struct mtd_info *mtd, loff_t ofs)
{
	return mtd->offset + (loff_t)mtd_div_by_eb(ofs, mtd) * mtd->parent->erasesize;
}

static int slc_io(struct mtd_info *mtd, loff_t start, struct mtd_oob_ops *ops,
		  bool read)
{
	struct mtd_info *master = mtd->parent;
	struct mtd_oob_ops adj;
	struct mtd_pairing_info info = { .group = 0 };
	u32 column, oobavail = mtd_oobavail(mtd, ops);
	int max_bitflips = 0, warning = 0;
	loff_t pos = start;

	ops->retlen = ops->oobretlen = 0;
	if (start < 0 || start > mtd->size || ops->len > mtd->size - start ||
	    (ops->len && !ops->datbuf) || (ops->ooblen && !ops->oobbuf) ||
	    ops->mode > MTD_OPS_RAW)
		return -EINVAL;
	if (ops->ooblen && (start == mtd->size || !oobavail || ops->ooboffs >= oobavail ||
	    ops->ooblen > (u64)(mtd_div_by_ws(mtd->size, mtd) -
		mtd_div_by_ws(start, mtd)) * oobavail - ops->ooboffs))
		return -EINVAL;
	/* No partial-page programs in the emulated SLC view. */
	if (!read && ops->len && (mtd_mod_by_ws(start, mtd) ||
				  mtd_mod_by_ws(ops->len, mtd)))
		return -EINVAL;
	while (ops->retlen < ops->len || ops->oobretlen < ops->ooblen) {
		struct mtd_ecc_stats before = master->ecc_stats;
		loff_t physical;
		int page, ret;

		if (pos >= mtd->size)
			return -EINVAL;
		column = mtd_mod_by_ws(pos, mtd);
		info.pair = mtd_div_by_ws(mtd_mod_by_eb(pos, mtd), mtd);
		page = master->pairing->get_wunit(master, &info);
		if (page < 0)
			return page;
		if (page >= master->erasesize / master->writesize)
			return -EINVAL;
		physical = slc_block_offset(mtd, pos) + (loff_t)page * mtd->writesize + column;
		adj = *ops;
		adj.retlen = adj.oobretlen = 0;
		adj.len = min_t(size_t, ops->len - ops->retlen, mtd->writesize - column);
		adj.ooboffs = pos == start ? ops->ooboffs : 0;
		adj.ooblen = min_t(size_t, ops->ooblen - ops->oobretlen,
				  ops->ooblen ? oobavail - adj.ooboffs : 0);
		adj.datbuf = adj.len ? ops->datbuf + ops->retlen : NULL;
		adj.oobbuf = adj.ooblen ? ops->oobbuf + ops->oobretlen : NULL;
		ret = read ? master->_read_oob(master, physical, &adj) :
			     master->_write_oob(master, physical, &adj);
		mtd->ecc_stats.corrected += master->ecc_stats.corrected - before.corrected;
		mtd->ecc_stats.failed += master->ecc_stats.failed - before.failed;
		if (adj.retlen > adj.len || adj.oobretlen > adj.ooblen)
			return -EIO;
		ops->retlen += adj.retlen;
		ops->oobretlen += adj.oobretlen;
		if (ret < 0 && (!read || !mtd_is_bitflip(ret)))
			return ret;
		if (adj.retlen != adj.len || adj.oobretlen != adj.ooblen)
			return -EIO;
		if (ret < 0)
			warning = ret;
		else
			max_bitflips = max(max_bitflips, ret);
		pos += mtd->writesize - column;
	}
	return warning ? warning : max_bitflips;
}

static int slc_read_oob(struct mtd_info *mtd, loff_t from, struct mtd_oob_ops *ops)
{
	return slc_io(mtd, from, ops, true);
}

static int slc_write_oob(struct mtd_info *mtd, loff_t to, struct mtd_oob_ops *ops)
{
	return slc_io(mtd, to, ops, false);
}

static int slc_erase(struct mtd_info *mtd, struct erase_info *instr)
{
	struct erase_info physical = *instr;
	int ret;

	if (mtd_mod_by_eb(instr->addr, mtd) || mtd_mod_by_eb(instr->len, mtd))
		return -EINVAL;
	physical.mtd = mtd->parent;
	physical.addr = slc_block_offset(mtd, instr->addr);
	physical.len = (u64)mtd_div_by_eb(instr->len, mtd) * mtd->parent->erasesize;
	ret = mtd_erase(mtd->parent, &physical);
	instr->state = physical.state;
	instr->fail_addr = MTD_FAIL_ADDR_UNKNOWN;
	if (physical.fail_addr >= physical.addr &&
	    physical.fail_addr - physical.addr < physical.len)
		instr->fail_addr = (u64)mtd_div_by_eb(physical.fail_addr - mtd->offset,
						   mtd->parent) * mtd->erasesize;
	return ret;
}

static int slc_isbad(struct mtd_info *mtd, loff_t ofs)
{
	return mtd_block_isbad(mtd->parent, slc_block_offset(mtd, ofs));
}

static int slc_isreserved(struct mtd_info *mtd, loff_t ofs)
{
	return mtd_block_isreserved(mtd->parent, slc_block_offset(mtd, ofs));
}

static int slc_markbad(struct mtd_info *mtd, loff_t ofs)
{
	int ret = mtd_block_markbad(mtd->parent, slc_block_offset(mtd, ofs));

	if (!ret)
		mtd->ecc_stats.badblocks++;
	return ret;
}

bool mtd_slc_is_valid(const struct mtd_info *mtd)
{
	return mtd->parent && mtd->_read_oob == slc_read_oob &&
		mtd->_erase == slc_erase && mtd->type == MTD_MLCNANDFLASH;
}

int mtd_slc_init(struct mtd_info *mtd)
{
	struct mtd_info *master = mtd->parent;
	struct mtd_pairing_info info = { .group = 0 };
	int pages, pairs, previous = -1;

	if (!master || master->parent || master->type != MTD_MLCNANDFLASH ||
	    !master->pairing || !master->pairing->get_wunit || master->pairing->ngroups < 2 ||
	    !master->_read_oob || !master->_write_oob || !master->_erase ||
	    !master->writesize || !master->erasesize || master->numeraseregions ||
	    master->erasesize % master->writesize || !mtd->size ||
	    mtd_mod_by_eb(mtd->offset, master) || mtd_mod_by_eb(mtd->size, master))
		return -EINVAL;
	pages = master->erasesize / master->writesize;
	if (pages % master->pairing->ngroups)
		return -EINVAL;
	pairs = pages / master->pairing->ngroups;
	/* Validate all lower pages before registering or issuing any NAND I/O. */
	for (info.pair = 0; info.pair < pairs; info.pair++) {
		int page = master->pairing->get_wunit(master, &info);

		if (page <= previous || page < 0 || page >= pages)
			return -EINVAL;
		previous = page;
	}
	mtd->erasesize = master->erasesize / master->pairing->ngroups;
	mtd->size /= master->pairing->ngroups;
	mtd->subpage_sft = 0;
	/* Route data and OOB through the same page-granular translation. */
	mtd->_read = NULL;
	mtd->_write = NULL;
	mtd->_read_oob = slc_read_oob;
	mtd->_write_oob = slc_write_oob;
	mtd->_erase = slc_erase;
	mtd->_block_isbad = master->_block_isbad ? slc_isbad : NULL;
	mtd->_block_isreserved = master->_block_isreserved ? slc_isreserved : NULL;
	mtd->_block_markbad = master->_block_markbad ? slc_markbad : NULL;
	/* Do not leave a linear-address back door through optional operations. */
	mtd->_panic_write = NULL;
	mtd->_get_unmapped_area = NULL;
	mtd->_lock = NULL;
	mtd->_unlock = NULL;
	mtd->_is_locked = NULL;
	return 0;
}
