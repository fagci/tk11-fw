ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00008000, LENGTH = 480K
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 64K
}

SECTIONS
{
    /* Абсолютные адреса регистров периферии из driver.a (.ARM.__AT_0x…).
       Без этого SDK-драйверы пишут в bit-band/SRAM, а не в реальные MMIO. */
    INCLUDE abs_regs.ld

    .vector_table :
    {
        . = ALIGN(4);
        KEEP(*(.vector_table))
    } > FLASH

    .metadata :
    {
        KEEP(*(.metadata.image_size))
        KEEP(*(.metadata.reserved0))
        KEEP(*(.metadata.const_data))
        KEEP(*(.metadata.user_data))
        KEEP(*(.metadata.sdk_ver))
        KEEP(*(.metadata.code_crc))
        KEEP(*(.metadata.code_mgc))
        KEEP(*(.metadata.osc32k_cap))
        KEEP(*(.metadata.reserved))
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

    /* Cache buffer - contains __udelay function, placed in FLASH */
    .cache_buffer :
    {
        . = ALIGN(4);
        *(.CACHE.4KBMEM)
    } > FLASH

    _sidata = .;  /* Load address for .data - after .text and cache */

    /* Stack — at START of RAM, SP = 0x20001000.
       Stack grows DOWN from 0x20001000 to 0x20000000.
       Allocate 4KB stack: 0x20000000-0x20000FFF (NOBITS). */
    .stack (NOLOAD) :
    {
        . = ALIGN(4);
        _stack_bottom = .;      /* 0x20000000 */
        . = . + 0x2000;         /* 8KB for stack */
        _stack_top = .;         /* TOP of stack (8KB) */
    } > RAM

    /* .data and .bss — AFTER stack, at 0x20001000.
       IMPORTANT: .data placed AFTER _stack_top! */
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
        _critical_start = .;
        *(.critical)
        . = ALIGN(4);
        _critical_end = .;
    } > RAM

    _end = .;
}
