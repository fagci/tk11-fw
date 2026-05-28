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

  /* Clear screen to black, draw text, then show */
  UI_ClearScreen();
  PrintSmall(0, 7, "Hello TK11!");
  PrintMedium(0, 20, "123.45678");
  PrintBiggestDigitsEx(0, 35, POS_C, C_INVERT, "123");
  ST7565_Blit();

  BK4819_Init();
  PrintSmall(0, 62, "CHID %u", BK4819_ReadChipId());
  ST7565_Blit();

  BK4819_SetFrequency(14500000);
  BK4819_SetModulation(MOD_FM);
  BK4819_RX_TurnOn();

  while (1) {
    delay_ms(1000);
  }
}
