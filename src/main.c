#include "type.h"
#include <stdint.h>

#include "cache.h"
#include "clk.h"
#include "driver/bk4819.h"
#include "driver/st7565.h"
#include "driver/systick.h"
#include "gpio.h"
#include "ui/graphics.h"
#include "watchdog.h"

void HardFault_Handler(void) {
  while (1) {
    __asm__("bkpt #0");
  }
}
#define _delay()                                                               \
  __asm volatile("nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n"             \
                 "nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n"             \
                 "nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n")

int main(void) {
  WdgDis();
  ClkModuleGateEn(GPIO_CLK_GATE_EN);
  systick_init();
  CacheInit();

  /* LCD backlight on A12 - strong drive (24mA) */
  GpioClrRegBits(GPIO_A_IE, GPIOA12);
  GpioSetRegBits(GPIO_A_OE, GPIOA12);
  GpioClrRegBits(GPIO_A_OUTDS, GPIOA12);
  GpioSetRegBits(GPIO_A_OUT, GPIOA12);

  /* Green LED on C13, Flashlight LED on C14 */
  GpioClrRegBits(GPIO_C_IE, GPIOC13 | GPIOC14);
  GpioSetRegBits(GPIO_C_OE, GPIOC13 | GPIOC14);
  GpioSetRegBits(GPIO_C_OUT, GPIOC13);
  GpioClrRegBits(GPIO_C_OUT, GPIOC14);

  /* ST7565 SPI LCD init */
  ST7565_Init();

  GpioClrRegBits(GPIO_A_IE, GPIOA10 | GPIOA11);
  GpioSetRegBits(GPIO_A_OE, GPIOA10 | GPIOA11);
  GpioSetRegBits(GPIO_A_OUT, GPIOA10 | GPIOA11);

  for (int i = 0; i < 5; i++) {
    GpioClrRegBits(GPIO_A_OUT, GPIOA10); // CS0 low
    delay_ms(10);
    GpioSetRegBits(GPIO_A_OUT, GPIOA10); // CS0 high
    delay_ms(10);
  }

  /* Clear screen to black, draw text, then show */
  UI_ClearScreen();
  PrintSmall(0, 7, "Hello TK11!");
  PrintMedium(0, 20, "123.45678");
  PrintBiggestDigitsEx(0, 35, POS_C, C_INVERT, "123");
  ST7565_Blit();

  UI_ClearScreen();
  UI_ClearStatus();
  BK4819_SelectReceiver(0);
  PrintSmall(0, 16 + 6 * 1, "BK 1: 0x%04X", BK4819_ReadRegister(0x00));
  BK4819_SelectReceiver(1);
  PrintSmall(0, 16 + 6 * 2, "BK 2: 0x%04X", BK4819_ReadRegister(0x00));
  ST7565_Blit();
  for (;;)
    ;

  UI_ClearScreen();

  ST7565_Blit();
  delay_ms(5000);

  _delay();
  // просто дёргаем CLK 8 раз без данных и смотри осциллографом
  // или хотя бы проверь что CS реально падает
  uint16_t id = BK4819_ReadChipId();

  BK4819_Init();
  BK4819_RX_TurnOn();

  BK4819_SetAGC(1, 1);
  BK4819_TuneTo(17230000, 1);

  while (1) {
    UI_ClearScreen();
    PrintSmall(0, 62 - 12, "CHID1 %u", id);
    PrintSmall(0, 62 - 6, "CHID %u", BK4819_ReadChipId());
    PrintSmall(0, 62, "RSSI %u", BK4819_ReadRegister(0x67) & 0x1F);
    ST7565_Blit();
    delay_ms(1000);
  }
}
