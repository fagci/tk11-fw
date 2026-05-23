ENTRY(Reset_Handler)

/* Загрузчик занимает 0x00000000–0x00007FFF (32K).
   Проверь реальный размер флэша у своего AP8048. */
MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00008000, LENGTH = 480K
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 64K
}

SECTIONS
{
    /* Таблица векторов: 16 системных + 16 периферийных = 128 байт */
    .vector_table :
    {
        . = ALIGN(4);
        KEEP(*(.vector_table))
    } > FLASH

    /* Метаданные прошивки: сразу за вектор-таблицей (offset 0x80) */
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
    } > FLASH

    .text :
    {
        . = ALIGN(4);
        KEEP(*(.text.Reset_Handler))    /* Reset_Handler первым */
        *(.text)
        *(.text*)
        *(.rodata)
        *(.rodata*)
        . = ALIGN(4);
        _etext = .;
    } > FLASH

    .ARM.exidx :
    {
        *(.ARM.exidx* .gnu.linkonce.armexidx.*)
    } > FLASH

    .data : AT(_etext)
    {
        _data = .;
        *(vtable)
        *(.data)
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > RAM

    .bss :
    {
        _bss = .;
        *(.bss)
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM

    ._stack :
    {
        . = ALIGN(4);
        PROVIDE(_stack_start = .);
        . = . + 0x1000;
        PROVIDE(_stack_end = .);
    } > RAM

    _end = .;
}

