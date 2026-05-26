.syntax unified
.cpu cortex-m3
.thumb

/* ------------------------------------------------------------------ */
/*  Вектор-таблица                                                      */
/* ------------------------------------------------------------------ */
.section .vector_table, "a"
.align 2
vector_table:
    /* Slot 0: начальное значение SP = вершина стека = 0x20001000 */
    .word _stack_top
    .word Reset_Handler
    .word NMI_Handler
    .word HardFault_Handler
    .word MemManage_Handler
    .word BusFault_Handler
    .word UsageFault_Handler
    .word 0
    .word 0
    .word 0
    .word 0
    .word SVC_Handler
    .word DebugMon_Handler
    .word 0
    .word PendSV_Handler
    .word SysTick_Handler

    /* Периферийные прерывания AP8048 */
    .word GPIO_Handler
    .word RTC_Handler
    .word IR_Handler
    .word FUART_Handler
    .word BUART_Handler
    .word PWC_Handler
    .word TIMER0_Handler
    .word USB_Handler
    .word DMA_CH0_Handler
    .word DMA_CH1_Handler
    .word DECODER_Handler
    .word SPIS_Handler
    .word SD_Handler
    .word SPIM_Handler
    .word TIMER1_Handler
    .word WATCHDOG_Handler

/* ------------------------------------------------------------------ */
/*  Метаданные прошивки                                                 */
/* ------------------------------------------------------------------ */
.section .metadata.image_size, "a"
    .word 0xFFFFFFFF

.section .metadata.pid_chksum, "a"
    .fill 40, 1, 0xFF   /* бинарь: +0x04..+0x2B, const_data начинается с +0x2C */

.section .metadata.const_data, "a"
    .word 0x00100000

.section .metadata.user_data, "a"
    .word 0x001A0000

.section .metadata.sdk_ver, "a"
    .byte 0x12, 0x02, 0x00, 0x01

.section .metadata.code_crc, "a"
    .word 0xFFFFFFFF

.section .metadata.code_mgc, "a"
    .word 0xB0BEBDC9

.section .metadata.osc32k_cap, "a"
    .word 0x00000706

/* (0xFC - 0xC4) = 56 байт заполнителя */
.section .metadata.reserved, "a"
    .fill 56, 1, 0xFF

.section .metadata.code_encrypt, "a"
    .word 0xFFFFFFFF

/* ------------------------------------------------------------------ */
/*  Reset Handler                                                       */
/* ------------------------------------------------------------------ */
.section .text.Reset_Handler, "ax"
.global Reset_Handler
.thumb_func
Reset_Handler:
    /* SP = _stack_top (0x20001000) */
    ldr   r0, =_stack_top
    mov   sp, r0

    /* Копируем .data из FLASH в RAM */
    ldr   r0, =_data
    ldr   r1, =_edata
    ldr   r2, =_sidata
    bl    copy_data

    /* Обнуляем .bss */
    ldr   r0, =_bss
    ldr   r1, =_ebss
    bl    zero_bss

    bl    main
    b     .

.thumb_func
copy_data:
    cmp   r0, r1
    bge   copy_data_done
    ldr   r3, [r2], #4
    str   r3, [r0], #4
    b     copy_data
copy_data_done:
    bx    lr

.thumb_func
zero_bss:
    cmp   r0, r1
    bge   zero_bss_done
    movs  r3, #0
    str   r3, [r0], #4
    b     zero_bss
zero_bss_done:
    bx    lr

/* ------------------------------------------------------------------ */
/*  Default handler и слабые псевдонимы                                */
/* ------------------------------------------------------------------ */
.section .text.Default_Handler, "ax"
.weak Default_Handler
.thumb_func
Default_Handler:
    b     Default_Handler

.macro WEAK_HANDLER name
.section .text.\name, "ax"
.weak \name
.thumb_func
\name:
    b Default_Handler
.endm

WEAK_HANDLER NMI_Handler
WEAK_HANDLER HardFault_Handler
WEAK_HANDLER MemManage_Handler
WEAK_HANDLER BusFault_Handler
WEAK_HANDLER UsageFault_Handler
WEAK_HANDLER SVC_Handler
WEAK_HANDLER DebugMon_Handler
WEAK_HANDLER PendSV_Handler
WEAK_HANDLER SysTick_Handler

WEAK_HANDLER GPIO_Handler
WEAK_HANDLER RTC_Handler
WEAK_HANDLER IR_Handler
WEAK_HANDLER FUART_Handler
WEAK_HANDLER BUART_Handler
WEAK_HANDLER PWC_Handler
WEAK_HANDLER TIMER0_Handler
WEAK_HANDLER USB_Handler
WEAK_HANDLER DMA_CH0_Handler
WEAK_HANDLER DMA_CH1_Handler
WEAK_HANDLER DECODER_Handler
WEAK_HANDLER SPIS_Handler
WEAK_HANDLER SD_Handler
WEAK_HANDLER SPIM_Handler
WEAK_HANDLER TIMER1_Handler
WEAK_HANDLER WATCHDOG_Handler
