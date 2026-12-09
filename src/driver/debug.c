#include "type.h"

#include "clk.h"
#include "debug.h"
#include "gpio.h"
#include "uart.h"
#include <string.h>

/*
 * Отладочный UART на BUART, TX = A25 (вариант 1).
 * Кабель цепляется на A25 (см. AGENTS.md). RX = A24 (вариант 1), только для
 * полноты — вывод идёт в одну сторону.
 *
 * ВАЖНО: BuartInit() сам включает тактирование? Нет — включаем модуль явно.
 * Скорость считается внутри от текущего клок-режима (RC48M ~48 МГц).
 */
void debug_init(void) {
  ClkModuleEn(BUART_CLK_EN);
  ClkModuleGateEn(GPIO_CLK_GATE_EN);

  GpioBuartTxIoConfig(1); /* TX: A25 */
  GpioBuartRxIoConfig(1); /* RX: A24 */

  BuartInit(115200, 8, 0, 1);

  /* Только передача: выключаем приём и RX-прерывания, чтобы шум на
     плавающем RX не выстреливал BUART_Handler. */
  BuartIOctl(UART_IOCTL_RXINT_SET, 0);
  BuartIOctl(UART_IOCTL_DISENRX_SET, 0);
}

void debug_print(const char *s) { BuartSend((uint8_t *)s, strlen(s)); }

void debug_println(const char *s) {
  debug_print(s);
  BuartSend((uint8_t *)"\r\n", 2);
}

void debug_hex(const char *label, uint32_t val) {
  const char hex[] = "0123456789ABCDEF";
  char buf[12] = "0x";
  for (int i = 7; i >= 0; i--)
    buf[2 + (7 - i)] = hex[(val >> (i * 4)) & 0xF];
  buf[10] = '\0';
  debug_print(label);
  debug_print(": ");
  debug_println(buf);
}
