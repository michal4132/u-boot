/* SPDX-License-Identifier: GPL-2.0-or-later */
/* BootROM-return SPL: explicit image, ROM context and GD/stack bounds. */
#include <asm-offsets.h>
OUTPUT_ARCH(arm)
ENTRY(_start)
MEMORY {
    image (rx) : ORIGIN = 0x10080800, LENGTH = 0x1580
    context (rw) : ORIGIN = 0x10081da0, LENGTH = 0x60
    stack (rw) : ORIGIN = 0x10081e00, LENGTH = 0x200
}
SECTIONS {
    .text : { KEEP(*(.vectors)) *(.text*) *(.glue*) } > image
    .rodata : { *(.rodata*) } > image
    /* The SoC entry hook initializes the context before any read. */
    .boot_context (NOLOAD) : { *(.boot_context) } > context
    .data : { *(.data*) . = ALIGN(4); } > image
    __image_copy_start = ORIGIN(image);
    __image_copy_end = .;
    __image_end = .;
    _image_binary_end = .;
    _end = .;
    .bss (NOLOAD) : { __bss_start = .; *(.bss*) *(COMMON) __bss_end = .; } > image
    __bss_size = __bss_end - __bss_start;
    __stack_bottom = ORIGIN(stack);
    __stack_top = ORIGIN(stack) + LENGTH(stack);
    __gd_start = __stack_top - GENERATED_GBL_DATA_SIZE;
    ASSERT(__gd_start > __stack_bottom, "Global data consumes the SPL stack")
    ASSERT(SIZEOF(.bss) == 0, "No generic BSS initialization in BootROM SPL")
    ASSERT(__image_end + 2 <= ORIGIN(image) + LENGTH(image), "USB CRC exceeds image region")
    ASSERT(SIZEOF(.boot_context) == 52, "RK3026 BootROM context layout changed")
    /DISCARD/ : { *(.comment) *(.note*) *(.ARM.attributes) *(.ARM.exidx*) *(.ARM.extab*) }
}
