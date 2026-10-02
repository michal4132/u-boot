// SPDX-License-Identifier: GPL-2.0+
/* Bounded-memory MTD image download. No FTL, raw/OOB IO, or bad-block updates. */
#include <malloc.h>
#include <mtd.h>
#include <rockusb_mtd.h>
#include <linux/err.h>

static struct {
	struct mtd_info *mtd;
	u8 *peb;
	u8 *verify;
	u64 *offsets;
	u64 size;
	u64 received;
	u32 buffered;
	u32 committed;
	u32 verify_size;
	int error;
} stream;

void rockusb_mtd_close(void)
{
	if (stream.mtd)
		put_mtd_device(stream.mtd);
	free(stream.offsets);
	free(stream.verify);
	free(stream.peb);
	memset(&stream, 0, sizeof(stream));
}

int rockusb_mtd_open(const char *name, u64 image_bytes)
{
	struct mtd_info *mtd;
	u32 needed, found = 0;
	u64 off;
	int ret;

	rockusb_mtd_close();
	mtd_probe_devices();
	mtd = get_mtd_device_nm(name);
	if (IS_ERR(mtd))
		return PTR_ERR(mtd);
	stream.mtd = mtd;
	ret = -EINVAL;
	/* Never export a master device or bypass a NAND lower-page mapping. */
	if (!mtd->parent || !(mtd->flags & MTD_WRITEABLE) || !image_bytes ||
	    !mtd->writesize || !mtd->erasesize || mtd->erasesize % 512 ||
	    mtd->erasesize % mtd->writesize ||
	    image_bytes > 0xffffffffULL || image_bytes > mtd->size ||
	    mtd_mod_by_eb(image_bytes, mtd) ||
	    mtd_mod_by_eb(mtd->size, mtd) ||
	    (mtd->type == MTD_MLCNANDFLASH &&
	     !(mtd->flags & MTD_SLC_ON_MLC_EMULATION)))
		goto fail;
	needed = mtd_div_by_eb(image_bytes, mtd);
	if (!needed)
		goto fail;
	stream.verify_size = max_t(u32, mtd->writesize, 512);
	if (mtd->erasesize % stream.verify_size)
		goto fail;
	stream.peb = malloc(mtd->erasesize);
	stream.verify = malloc(stream.verify_size);
	stream.offsets = calloc(needed, sizeof(*stream.offsets));
	ret = -ENOMEM;
	if (!stream.peb || !stream.verify || !stream.offsets)
		goto fail;
	/* Fix the good-block mapping before any image byte can be programmed. */
	for (off = 0; off < mtd->size && found < needed; off += mtd->erasesize) {
		ret = mtd_block_isbad(mtd, off);
		if (ret < 0)
			goto fail;
		if (!ret)
			stream.offsets[found++] = off;
	}
	ret = -ENOSPC;
	if (found != needed)
		goto fail;
	stream.size = image_bytes;
	return 0;
fail:
	rockusb_mtd_close();
	return ret;
}

static int rockusb_mtd_commit(void)
{
	struct mtd_info *mtd = stream.mtd;
	u64 off = stream.offsets[stream.committed];
	struct erase_info erase = { .mtd = mtd, .addr = off,
				    .len = mtd->erasesize };
	u32 page, i;
	size_t retlen;
	int ret;

	ret = mtd_block_isbad(mtd, off);
	if (ret)
		return ret < 0 ? ret : -EIO;
	ret = mtd_erase(mtd, &erase);
	if (ret || erase.state == MTD_ERASE_FAILED)
		return ret ? ret : -EIO;
	for (page = 0; page < mtd->erasesize; page += stream.verify_size) {
		const u8 *data = stream.peb + page;

		for (i = 0; i < stream.verify_size && data[i] == 0xff; i++)
			;
		/* Preserve erased pages: programming FF would still write ECC. */
		if (i != stream.verify_size) {
			retlen = 0;
			ret = mtd_write(mtd, off + page, stream.verify_size, &retlen, data);
			if (ret || retlen != stream.verify_size)
				return ret ? ret : -EIO;
		}
		/* Verify even skipped pages; stale contents must not be accepted. */
		memset(stream.verify, 0xa5, stream.verify_size);
		retlen = 0;
		ret = mtd_read(mtd, off + page, stream.verify_size,
			       &retlen, stream.verify);
		if ((ret && !mtd_is_bitflip(ret)) || retlen != stream.verify_size)
			return ret && !mtd_is_bitflip(ret) ? ret : -EIO;
		if (memcmp(data, stream.verify, stream.verify_size))
			return -EIO;
	}
	stream.committed++;
	stream.buffered = 0;
	return 0;
}

int rockusb_mtd_write(u64 offset, const void *buf, size_t len)
{
	const u8 *data = buf;
	u32 amount;
	int ret;

	if (stream.error)
		return stream.error;
	if (!stream.mtd || !len || !buf || offset != stream.received ||
	    offset >= stream.size || len > stream.size - offset ||
	    (offset & 511) || (len & 511)) {
		stream.error = -EINVAL;
		return stream.error;
	}
	while (len) {
		amount = min_t(size_t, len, stream.mtd->erasesize - stream.buffered);
		memcpy(stream.peb + stream.buffered, data, amount);
		stream.buffered += amount;
		stream.received += amount;
		data += amount;
		len -= amount;
		if (stream.buffered == stream.mtd->erasesize) {
			ret = rockusb_mtd_commit();
			if (ret) {
				stream.error = ret;
				return ret;
			}
		}
	}
	return 0;
}

bool rockusb_mtd_done(void)
{
	return stream.mtd && !stream.error && stream.received == stream.size &&
	       !stream.buffered;
}
