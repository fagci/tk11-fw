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

static inline void led_off(void) { GpioClrRegBits(GPIO_A_OUT, GPIOC12); }
static inline void led_on(void) { GpioSetRegBits(GPIO_A_OUT, GPIOC12); }

void HardFault_Handler(void) {
  while (1) {
    led_on();
    delay_ms(200);
    led_off();
    delay_ms(200);
    // __asm__("bkpt #0");
  }
}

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
  GpioSetRegBits(GPIO_C_OUT, GPIOC14);

  /* ST7565 SPI LCD init */
  ST7565_Init();
  /* Clear screen to black, draw text, then show */
  UI_ClearScreen();
  PrintSmall(0, 7, "Hello TK11!");
  PrintMedium(0, 20, "123.45678");
  PrintBiggestDigitsEx(0, 35, POS_C, C_INVERT, "123");
  ST7565_Blit();

  GpioClrRegBits(GPIO_A_IE, GPIOA10 | GPIOA11);
  GpioSetRegBits(GPIO_A_OE, GPIOA10 | GPIOA11);
  GpioSetRegBits(GPIO_A_OUT, GPIOA10 | GPIOA11);

  UI_ClearScreen();
  UI_ClearStatus();
  BK4819_SelectReceiver(0);
  PrintSmall(0, 16 + 6 * 1, "BK 1: 0x%04X", BK4819_ReadRegister(0x00));
  BK4819_SelectReceiver(1);
  PrintSmall(0, 16 + 6 * 2, "BK 2: 0x%04X", BK4819_ReadRegister(0x00));
  ST7565_Blit();
  for (;;) {
    delay_ms(1000);
  }
}
