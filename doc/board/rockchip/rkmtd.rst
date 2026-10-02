.. SPDX-License-Identifier: GPL-2.0+
.. Copyright (C) 2023 Johan Jonker <jbx6244@gmail.com>

RKMTD
=====

Info
----

The command rkmtd creates a virtual block device to transfer
Rockchip boot block data to and from NAND with block orientated
tools like "ums" and "rockusb".

It uses the Rockchip MTD driver to scan for boot blocks and copies
data from the first block in a GPT formatted virtual disk.
An empty boot area is also accepted; reads then return an empty logical image.
This virtual disk is not a whole-NAND block device or an FTL.

RK3026 boot-page reads go directly through hardware ECC, without a preliminary
raw erased-page read. For the ID-checked Micron ``2c44444ba900``, an uncorrectable
result enters the captured vendor loader's read-retry sequence: SET FEATURES
``0x89`` with four bytes ``mode, 0, 0, 0``, modes 1 through 7. The command uses
one address cycle. Each mode is followed by an ECC read of the same page.
Retry stops when a read needs fewer than 3/4 of the ECC strength in corrections
(strictly fewer than 18 for boot-page BCH24), or after mode 7. An initially
correctable read does not enter this sequence, even at the warning threshold.

Like the loader, the reader preserves the first successfully decoded data/OOB
while later attempts test the correction count. MTD reports that retained
copy's correction count/statistics, rather than the loader's private ``0x100``
warning code. Failed attempts do not accumulate false failure counts after a
successful decode. If no attempt decodes, the result is ``-EBADMSG``. Erased
pages are not synthesized as successful reads: the scan skips unreadable
headers without marking, erasing or programming them.

Mode 0 is restored on every exit after entering retry, including transport
errors and failed feature writes. Ready waits are bounded; transport and restore
errors abort the operation, including OOB-only checks. These feature writes
change volatile read settings, not NAND contents. Explicitly authorized flashing
remains a separate action. The retry sequence does not change BCH configuration,
SPL or other chips' read behavior, and has not yet been validated on hardware.

There is no separate arm command. A sequential transfer must start at
partition "loader1", LBA 64. The driver validates the v1 header, image bounds
and lower-page map and buffers the complete image (up to 1 MiB) before erasing
anything. Missing, replayed, out-of-order or excess sectors fail closed.

After the last sector, the image is written into one contiguous slot starting
at ``rockchip,boot-write-start``. The lower-page map restarts at each eraseblock;
OOB links remain relative to the original header and bridge block boundaries.
Only blocks needed by this image are erased. All required blocks are checked
for bad markers before the first erase; a bad block fails the update rather
than relocating it. The slot must fit entirely within ``rockchip,boot-blks``.

ECC-corrected readback of the entire image and its physical page chain must
match before the final write succeeds. Correctable-bitflip warnings are
accepted; uncorrectable ECC, short I/O, erase/program failures and mismatches
are errors. After failure a new attachment is required; a successful upload
can be followed by another complete upload without an authorization step.

Loss of power during erase/program can leave the slot incomplete. This is
not an atomic update or an automatic recovery mechanism, and no backup copy
is reserved inside the slot. Retain a host backup and independent MaskROM
recovery route. Existing copies occupying continuation blocks are replaced.

Limitations
-----------

- Support with CONFIG_ROCKCHIP_NAND MTD driver only.
- Support for Rockchip boot block header type 1 only.
- Pattern for listed NAND IDs only. (Logic still not disclosed by Rockchip)
- The MTD framework driver data and NAND ID must be extracted at a lower level.
- Reads serve the attached logical image in RAM, not fresh physical NAND/OOB.
  They are not a complete backup; post-write physical ECC verification happens
  inside the write transaction, before success is reported.
- Only bootloader provisioning is supported, not a UBI image or filesystem.

Available rkmtd commands
------------------------

.. code-block:: bash

        rkmtd bind <label>      - bind RKMTD device
        rkmtd unbind <label>    - unbind RKMTD device
        rkmtd info [<label>]    - show all available RKMTD devices
        rkmtd dev [<label>]     - show or set current RKMTD device

The NAND node's optional ``rockchip,boot-write-start`` (default zero) selects
the first block of the fixed slot. Its extent is derived from the 1 MiB image
limit and the per-block lower-page capacity (rounded down to a power of two).
On RK3026 Power SD, this is blocks 2 through 5, with 128 boot pages per block.

U-boot settings
---------------

Config to enable Rockchip MTD support:

.. code-block:: bash

        CONFIG_MTD=y
        CONFIG_MTD_RAW_NAND=y
        CONFIG_SYS_NAND_DRIVER_ECC_LAYOUT=y
        CONFIG_SYS_NAND_USE_FLASH_BBT=y
        CONFIG_ROCKCHIP_NAND=y

Option to keep existing NAND data unchanged:

.. code-block:: bash

        CONFIG_ROCKCHIP_NAND_SKIP_BBTSCAN=y

Commands to enable:

.. code-block:: bash

        CONFIG_CMD_USB=y
        CONFIG_CMD_RKMTD=y
        CONFIG_CMD_ROCKUSB=y
        CONFIG_CMD_USB_MASS_STORAGE=y

Linux Host (PC) tool commands combinations that work
----------------------------------------------------

.. table::
   :widths: 20 44

   ==================== ============================================
   U-boot               Linux
   ==================== ============================================
   rkmtd bind boot
   rockusb 0 rkmtd 0
                        upgrade_tool pl

                        upgrade_tool rl 64 512 idbloader_backup.img

                        upgrade_tool wl 64 idbloader.img

                        upgrade_tool rd

                        rkdeveloptool ppt

                        rkdeveloptool rl 64 512 idbloader_backup.img

                        rkdeveloptool wlx loader1 idbloader.img

                        rkdeveloptool wl 64 idbloader.img

                        rkdeveloptool rd

                        rkflashtool r 64 512 > idbloader_backup.img

                        rkflashtool w 64 <sectors> < idbloader.img
   ums 0 rkmtd 0
                        dd if=/dev/sda1 of=idbloader_backup.img

                        dd if=idbloader.img of=/dev/sda1
   ==================== ============================================

The examples are alternatives, not a script to run in sequence.
The sector count must be the image's actual byte length
divided by 512. Do not append padding beyond the length declared in the ROM
header or overwrite the synthetic GPT. An image built with ``mkimage -B 4000``
includes 32-sector alignment padding in that declared length and can be sent
with stock rkflashtool's fixed-size chunks. Its named-partition syntax parses
legacy parameter text, not this virtual GPT; use numeric offsets with rkflashtool
or ``rkdeveloptool wlx <GPT-name> <image>`` for named writes.
On ACM-only boards, ``rockusb`` suspends the USB serial console while it owns
the controller. See :doc:`rk3026` for board-specific restrictions.

Development diagnostics
-----------------------

The bring-up-only SRAM/BCH traces, ``rkmtd readtest`` and ``rkmtd bbtread``
vendor-journal capture command have been removed. Earlier revisions contain
their source; saved captures can still be analyzed with the host-side tools.
Normal ECC reads, vendor-compatible voltage retries and bootloader readback
verification are unchanged. The one-time ``nandbbt`` import/verify commands and
their NAND-core/controller hooks have also been removed. Standard mirrored BBT
loading and updates remain; an existing BBT is required for data-area writes.
Saved migration captures and host decoders remain available outside U-Boot.
RKMTD does not require SHA-256 or a platform watchdog-service hook.
