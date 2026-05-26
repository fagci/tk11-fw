#include "type.h"
#include <stdint.h>

#include "cache.h"
#include "clk.h"
#include "gpio.h"
#include "watchdog.h"
#include "driver/systick.h"
#include "driver/st7565.h"

void HardFault_Handler(void) {
  while (1) {
    __asm__("bkpt #0");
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
  GpioClrRegBits(GPIO_A_OUTDS, GPIOA12);  /* Strong drive 24mA */
  GpioSetRegBits(GPIO_A_OUT, GPIOA12);

  /* Green LED on C13, Flashlight LED on C14 */
  GpioClrRegBits(GPIO_C_IE, GPIOC13 | GPIOC14);
  GpioSetRegBits(GPIO_C_OE, GPIOC13 | GPIOC14);
  GpioSetRegBits(GPIO_C_OUT, GPIOC13);  /* Green LED on */
  GpioClrRegBits(GPIO_C_OUT, GPIOC14);  /* Flashlight LED off */

  /* ST7565 SPI LCD init */
  ST7565_Init();

  /* Fill screen with all pixels on (test pattern) */
  ST7565_FillScreen(0xFF);
  ST7565_Blit();

  while (1) {
    delay_ms(1000);
  }
}