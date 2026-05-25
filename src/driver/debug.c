#include "type.h"

#include "clk.h"
#include "debug.h"
#include "gpio.h"
#include "uart.h"
#include <string.h>

void debug_init(void) {
  ClkModuleDis(FUART_CLK_EN);
  ClkModuleEn(FUART_CLK_EN);
  GpioFuartTxIoConfig(1);    /* Например, GPIO_A[18] */
  GpioFuartRxIoConfig(1);    /* Например, GPIO_A[17] */
  FuartInit(38400, 8, 0, 1); // Или 38400
}

void debug_print(const char *s) { FuartSend((uint8_t *)s, strlen(s)); }

void debug_println(const char *s) {
  debug_print(s);
  FuartSend((uint8_t *)"\r\n", 2);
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
