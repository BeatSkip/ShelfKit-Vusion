/* EFR32FG22C121F256 (V300 7.4" Ganymede) application linked behind the 16 KB
 * ShelfKit OTA bootloader (platform/efr32xg22/bootloader at 0x00000000..0x00003FFF).
 * Application occupies 0x00004000..0x0003FFFF (240 KB, 30 x 8 KB flash pages). */

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00004000, LENGTH = 240K
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 32K
}

ENTRY(Reset_Handler)

SECTIONS
{
    .text :
    {
        KEEP(*(.vectors))
        KEEP(*(.fwinfo))            /* SKFW + SKBD markers: never garbage-collected */
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
    } > FLASH

    .ARM.exidx : { *(.ARM.exidx*) } > FLASH

    _sidata = LOADADDR(.data);
    .data :
    {
        _sdata = .;
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH

    .bss (NOLOAD) :
    {
        _sbss = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM

    _estack = ORIGIN(RAM) + LENGTH(RAM);
}
