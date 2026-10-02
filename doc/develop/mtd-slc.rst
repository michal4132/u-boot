SLC-on-MLC partitions
====================

U-Boot supports the Linux ``MTD_SLC_ON_MLC_EMULATION`` partition flag and
``slc-mode`` fixed-partition property. The NAND driver must supply a validated
``struct mtd_pairing_scheme``. Merely setting the property on raw MLC is rejected.

The partition's offset and declared size remain physical addresses. Its exposed
size and eraseblock size are divided by the pairing group's count; its page size
does not change. The MTD type remains ``MTD_MLCNANDFLASH``. UBI accepts registered
emulated partitions but rejects unconverted raw MLC before scanning the medium.

Reads and writes, including OOB, are split at logical page boundaries and mapped
through pairing group zero. Corrected-bit maxima, ECC statistics, failed reads,
partial completion and short transfers are preserved. Writes require complete
data pages; subpage writes are disabled. Erase, bad-block, reserved-block and
mark-bad operations use physical eraseblocks, with erase failure addresses
translated back to logical offsets. No data is moved and no bad blocks are
automatically skipped by this layer; UBI performs its own block management.

This initial implementation requires a direct partition of a uniform-eraseblock
MLC master with read/write-OOB and erase callbacks. The lower-page sequence must
be strictly increasing and fit within each block. Nested emulation, unaligned
or out-of-range partitions and absent/invalid pairing descriptions are rejected.
Linear-address panic-write, mapping and lock callbacks are not exposed through
the emulated partition. Partition creation does not erase or program NAND.

The RK3026's boot partition is not converted by this code. The optional UBI profile
enables a data partition, but its backend requires an existing flash bad-block
table; it never creates one automatically. Migration and hardware qualification
are still required. The exact Micron ID supplies its vendor type-3
lower-page sequence, but explicitly refuses unknown upper-page pair queries.
The synthetic sandbox scheme is not a physical-chip pairing specification.

Run ``ut dm mtdslc*`` in a sandbox build to exercise the actual partition and MTD
callbacks. These tests use fake NAND, not an electrical NAND model.

Loading existing NAND bad-block tables
-------------------------------------

Controllers whose full-page layout overwrites physical factory markers must
preserve the original bad-block map before enabling writes. The NAND core's
``NAND_BBT_LOAD_ONLY`` option supports loading an already provisioned flash BBT
without creating, repairing, scrubbing or persisting reserved-block markings.
It returns ``-ENODATA`` if no usable table exists. Transport errors and short
reads propagate; an uncorrectable candidate is skipped in favour of a mirror.
Corrected reads are accepted without an automatic rewrite. Explicit updates
return ``-EROFS`` while the flag remains set.

A driver may clear this flag after a successful load to permit subsequent
explicit bad-block updates. This does not provide an initial factory-map import,
a transactional migration, or automatic relocation of failed table blocks.
Run ``ut dm nand_bbt*`` to check missing/error/fallback cases, tail reservation,
version wrap and mirrored persistence using the real NAND BBT implementation.
