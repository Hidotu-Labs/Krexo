ENTRY(_start)
OUTPUT_FORMAT("binary")

SECTIONS
{
    . = 0x8000;

    .text :
    {
        *(.text.entry)
        *(.text.bios_disk)
        ASSERT(. <= 0x10000, "BIOS disk thunk must fit below 64 KiB");
        *(.text)
    }

    .rodata :
    {
        *(.rodata)
    }

    .data :
    {
        *(.data)
    }

    .bss :
    {
        *(.bss)
        *(COMMON)
    }

    ASSERT(. <= 0x20000, "Stage 2 overlaps the BIOS disk stack")

    /DISCARD/ :
    {
        *(.comment)
        *(.note*)
    }
}
