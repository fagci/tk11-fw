ENTRY(Reset_Handler)

/* Bootloader: 0x00000000–0x00007FFF (32K).
   User image starts at 0x00008000. */
MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00008000, LENGTH = 480K
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 64K
}

SECTIONS
{
    /* Таблица векторов: 32 слова = 0x80 байт */
    .vector_table :
    {
        . = ALIGN(4);
        KEEP(*(.vector_table))
    } > FLASH

    /* Метаданные прошивки: offset 0x80 от начала FLASH (0x8080 абс.) */
    .metadata :
    {
        KEEP(*(.metadata.image_size))   /* +0x00 = 0x8080 */
        KEEP(*(.metadata.pid_chksum))   /* +0x04 = 0x8084 */
        KEEP(*(.metadata.const_data))   /* +0x0C = 0x808C */
        KEEP(*(.metadata.user_data))    /* +0x10 = 0x8090 */
        KEEP(*(.metadata.sdk_ver))      /* +0x14 = 0x8094 */
        KEEP(*(.metadata.code_crc))     /* +0x18 = 0x8098 */
        KEEP(*(.metadata.code_mgc))     /* +0x1C = 0x809C */
        KEEP(*(.metadata.osc32k_cap))   /* +0x20 = 0x80A0 */
        KEEP(*(.metadata.reserved))     /* +0x24 = 0x80A4, size=0x58 */
        KEEP(*(.metadata.code_encrypt)) /* +0x7C = 0x80FC */
    } > FLASH

    .text :
    {
        . = ALIGN(4);
        KEEP(*(.text.Reset_Handler))
        *(.text)
        *(.text*)
        *(i.*)                  /* Keil/ARMCC: секции функций */
        *(.emb_text)            /* Keil: inline asm */
        *(.driver.isr)          /* Keil: ISR */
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

    /*
     * Стек — первые 0x1000 байт RAM, как в оригинальном SDK startup.c.
     * SP стартует с 0x20001000 (вершина, стек растёт вниз к 0x20000000).
     * NOLOAD — в FLASH не попадает, только резервирует адреса.
     */
    .stack (NOLOAD) :
    {
        . = ALIGN(4);
        _stack_bottom = .;      /* 0x20000000 */
        . = . + 0x1000;
        _stack_top = .;         /* 0x20001000 — начальное значение SP */
    } > RAM

    /* SDK cache buffer */
    .cache_mem (NOLOAD) :
    {
        *(CACHE.4KBMEM)
    } > RAM

    /* Инициализированные переменные: LMA во FLASH, VMA в RAM */
    .data : AT(_sidata)
    {
        . = ALIGN(4);
        _data = .;
        sram_data_start = .;    /* алиас для driver.a */
        *(vtable)
        *(.data)
        *(.data*)
        . = ALIGN(4);
        _edata = .;
        sram_data_end = .;
    } > RAM

    /* Неинициализированные переменные */
    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _bss = .;
        __bss_start__ = .;      /* алиас для driver.a */
        *(.bss)
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
        __bss_end__ = .;
    } > RAM

    _end = .;
}
