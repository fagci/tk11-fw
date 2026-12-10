#include "type.h"

#include "clk.h"
#include "debug.h"
#include "gpio.h"
#include "misc.h"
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

/* Приём команд. keyboard_init() возвращает A24 в GPIO (чтобы не грузить
 * делитель PTT), поэтому RX включаем заново после него. Приём — опросом
 * FIFO, прерывание не нужно. */
void debug_rx_init(void) {
  GpioBuartRxIoConfig(1);
  BuartIOctl(UART_IOCTL_RX_ERR_INT_SET, 0);
  BuartIOctl(UART_IOCTL_RXINT_SET, 0);
  BuartIOctl(UART_IOCTL_RXFIFO_CLR, 0);
  BuartIOctl(UART_IOCTL_DISENRX_SET, 1);
}

/* -1 — байта нет (неблокирующий опрос). */
int debug_getc(void) {
  uint8_t c;
  if (BuartRecv(&c, 1, 0) == 1)
    return (int)c;
  return -1;
}

void debug_print(const char *s) { BuartSend((uint8_t *)s, strlen(s)); }

void debug_println(const char *s) {
  debug_print(s);
  BuartSend((uint8_t *)"\r\n", 2);
}

void debug_putc(char c) { BuartSend((uint8_t *)&c, 1); }

/* Компактный вывод чисел без printf: UART-консоль заметно дешевле по коду. */
void debug_u32(uint32_t v) {
  char b[10];
  uint8_t n = 0;
  if (!v)
    b[n++] = '0';
  while (v) {
    b[n++] = (char)('0' + v % 10u);
    v /= 10u;
  }
  while (n)
    debug_putc(b[--n]);
}

/* Частота в единицах 10 Гц как "433.50000". */
void debug_f10(uint32_t f) {
  char d[5];
  uint32_t fr = f % MHZ;
  debug_u32(f / MHZ);
  debug_putc('.');
  for (uint8_t i = 5u; i; i--) {
    d[i - 1u] = (char)('0' + fr % 10u);
    fr /= 10u;
  }
  BuartSend((uint8_t *)d, 5);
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
