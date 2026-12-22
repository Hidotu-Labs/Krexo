ENTRY(kernel_main)

SECTIONS
{
    /* Default kernel base address: 2 MiB. */
    PROVIDE(KREXO_KERNEL_BASE = 0x200000);
    . = KREXO_KERNEL_BASE;

    .text :
    {
        *(.text)
    }

    .rodata :
    {
        *(.rodata)
    }

    .krexo_requests ALIGN(0x1000) :
    {
        KEEP(*(.krexo_requests_start))
        KEEP(*(.krexo_requests))
        KEEP(*(.krexo_requests_end))
    }

    .data :
    {
        *(.data)
    }

    .bss :
    {
        *(COMMON)
        *(.bss)
    }
}
