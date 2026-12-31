/* Linker script for Standalone ThreadX OS on NEC/Renesas EMMA Mobile 1-D512 (ARM1176JZF-S)
 *
 * SDRAM layout (64 MiB: 0x30000000 - 0x33FFFFFF):
 *   0x30000000 - 0x30000FFF : ARM exception vectors + LS-100 fast-boot trampoline (0x300000CC)
 *   0x30001000 - 0x31AFFFFF : .text, .rodata, .init_array, .data, .bss, exception stacks
 *   0x31B00000 - 0x31B04FFF : Static L1 (16 KiB) + L2 (1 KiB) MMU page tables
 *   0x31C00000 - 0x337FFFFF : ThreadX system byte pool (28 MiB cached)
 *   0x33800000 - 0x33FFFFFF : Uncached DMA-coherent region (8 MiB: LCD FB, USB buffers, future audio)
 */

ENTRY(_start)

MEMORY
{
    SDRAM_VECT (rx)  : ORIGIN = 0x30000000, LENGTH = 4K
    SDRAM_CODE (rwx) : ORIGIN = 0x30001000, LENGTH = 0x01AFF000
    SDRAM_MMU  (rw)  : ORIGIN = 0x31B00000, LENGTH = 64K
    SDRAM_POOL (rw)  : ORIGIN = 0x31C00000, LENGTH = 0x01C00000
    SDRAM_DMA  (rw)  : ORIGIN = 0x33800000, LENGTH = 0x00800000
}

SECTIONS
{
    .vectors 0x30000000 :
    {
        KEEP(*(.vectors))
    } > SDRAM_VECT

    .text 0x30001000 :
    {
        *(.text.startup*)
        *(.text .text.*)
        *(.glue_7 .glue_7t)
        . = ALIGN(8);
    } > SDRAM_CODE

    .rodata :
    {
        *(.rodata .rodata.*)
        . = ALIGN(8);
    } > SDRAM_CODE

    .init_array :
    {
        . = ALIGN(4);
        __init_array_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
    } > SDRAM_CODE

    .ARM.extab : { *(.ARM.extab*) } > SDRAM_CODE
    .ARM.exidx : { *(.ARM.exidx*) } > SDRAM_CODE

    .data :
    {
        . = ALIGN(8);
        __data_start = .;
        *(.data .data.*)
        . = ALIGN(8);
        __data_end = .;
    } > SDRAM_CODE

    .bss (NOLOAD) :
    {
        . = ALIGN(8);
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(8);
        __bss_end = .;
    } > SDRAM_CODE

    .stacks (NOLOAD) :
    {
        . = ALIGN(8);
        __stack_bottom = .;
        . += 0x1000; __und_stack_top = .;
        . += 0x1000; __abt_stack_top = .;
        . += 0x1000; __fiq_stack_top = .;
        . += 0x4000; __irq_stack_top = .;
        . += 0x4000; __svc_stack_top = .;
        __stack_top = .;
        _end = .;
    } > SDRAM_CODE

    .mmu_tables (NOLOAD) :
    {
        __mmu_l1_table = 0x31B00000;
        __mmu_l2_table = 0x31B04000;
    } > SDRAM_MMU

    .tx_pool (NOLOAD) :
    {
        __tx_pool_start = 0x31C00000;
        __tx_pool_end   = 0x33800000;
    } > SDRAM_POOL

    .dma_uncached (NOLOAD) :
    {
        . = ALIGN(64);
        __dma_start = .;
        *(.dma_uncached .dma_uncached.*)
        . = ALIGN(64);
        __dma_end = .;
    } > SDRAM_DMA

    /DISCARD/ :
    {
        *(.comment)
        *(.note.*)
        *(.eh_frame*)
    }
}
