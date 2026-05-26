ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00008000, LENGTH = 480K
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 64K
}

SECTIONS
{
    .vector_table :
    {
        . = ALIGN(4);
        KEEP(*(.vector_table))
    } > FLASH

    .metadata :
    {
        KEEP(*(.metadata.image_size))
        KEEP(*(.metadata.pid_chksum))
        KEEP(*(.metadata.const_data))
        KEEP(*(.metadata.user_data))
        KEEP(*(.metadata.sdk_ver))
        KEEP(*(.metadata.code_crc))
        KEEP(*(.metadata.code_mgc))
        KEEP(*(.metadata.osc32k_cap))
        KEEP(*(.metadata.reserved))
        KEEP(*(.metadata.code_encrypt))
    } > FLASH

    .text :
    {
        . = ALIGN(4);
        KEEP(*(.text.Reset_Handler))
        *(.text)
        *(.text*)
        *(i.*)
        *(.emb_text)
        *(.driver.isr)
        *(.rev16_text)
        *(.revsh_text)
        *(.constdata)
        *(.constdata*)
        *(.rodata)
        *(.rodata*)
        *(.ARM.exidx* .gnu.linkonce.armexidx.*)
        . = ALIGN(4);
        _etext = .;
    } > FLASH

    _sidata = _etext;

    /* Стек — в НАЧАЛЕ RAM, SP = 0x20001000.
       Стек растёт ВНИЗ от 0x20001000 к 0x20000000.
       Выделяем 4KB стека: 0x20000000-0x20000FFF (NOBITS). */
    .stack (NOLOAD) :
    {
        . = ALIGN(4);
        _stack_bottom = .;      /* 0x20000000 */
        . = . + 0x1000;         /* 4KB для стека */
        _stack_top = .;         /* 0x20001000 — ВЕРШИНА стека */
    } > RAM

    /* .data и .bss — ПОСЛЕ стека, на 0x20001000.
       ВАЖНО: .data размещается ВЫШЕ _stack_top! */
    .data : AT(_sidata)
    {
        . = ALIGN(4);
        _data = .;              /* 0x20001000 */
        sram_data_start = .;
        *(vtable)
        *(.data)
        *(.data*)
        . = ALIGN(4);
        _edata = .;
        sram_data_end = .;
    } > RAM

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _bss = .;
        __bss_start__ = .;
        *(.bss)
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
        __bss_end__ = .;
    } > RAM

    /* Critical vars section - placed after .bss to avoid framebuffer overwrites */
    .critical (NOLOAD) :
    {
        . = ALIGN(4);
        *(.critical)
        . = ALIGN(4);
    } > RAM

    _end = .;
}