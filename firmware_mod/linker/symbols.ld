/* Linker script for Olympus DM-5 (v1.51) Dual-Boot Slot 2 C Overlay
 *
 * Linked into the 2 MiB cached RWX SDRAM carve-out at 0x33600000..0x337FFFFF
 * (cached OS heap upper bound at 0x30000284 lowered from 0x33800000 -> 0x33600000).
 * L1 page table (0x30DEC000) already maps 0x30000000..0x337FFFFF as AP=1, TEX=4, B=1, XN=0.
 */

MEMORY
{
    OVERLAY (rwx) : ORIGIN = 0x33600000, LENGTH = 2M
}

SECTIONS
{
    . = ORIGIN(OVERLAY);
    __overlay_start = .;

    .text : ALIGN(4)
    {
        *(.text.startup*)
        *(.text .text.*)
    } > OVERLAY

    .rodata : ALIGN(4)
    {
        *(.rodata .rodata.*)
    } > OVERLAY

    .data : ALIGN(4)
    {
        *(.data .data.*)
    } > OVERLAY

    . = ALIGN(4);
    __overlay_load_end = .;

    .bss (NOLOAD) : ALIGN(4)
    {
        __overlay_bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        __overlay_bss_end = .;
    } > OVERLAY

    __overlay_end = .;

    /DISCARD/ :
    {
        *(.ARM.exidx* .ARM.extab* .comment .note* .eh_frame*)
    }
}
