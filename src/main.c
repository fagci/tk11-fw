
#include "driver/debug.h"
#include "driver/systick.h"
#include "type.h"
#include <stdint.h>

#include "clk.h"
#include "gpio.h"
#include "watchdog.h"

#include "st7565.h"

// volatile bool gRedrawScreen = true;

void HardFault_Handler(void) {
  // читаем PC из стека (r2 = SP, [r2+24] = PC)
  volatile uint32_t *sp;
  __asm volatile("mov %0, sp" : "=r"(sp));
  volatile uint32_t pc = sp[6]; // PC в момент fault
                                //

  // мигаем PC побитово (1=длинный, 0=короткий)
  while (1) {
    for (int bit = 31; bit >= 0; bit--) {
      uint32_t on = (pc >> bit) & 1 ? 600 : 200;
      GpioSetRegBits(GPIO_A_OUT, GPIOA12);
      for (volatile uint32_t i = 0; i < on * 10000; i++)
        ;
      GpioClrRegBits(GPIO_A_OUT, GPIOA12);
      for (volatile uint32_t i = 0; i < 200000; i++)
        ;
    }
    for (volatile uint32_t i = 0; i < 2000000; i++)
      ;
  }
}

int main(void) {

  WdgDis();
  ClkModuleGateEn(GPIO_CLK_GATE_EN);
  // GpioSwIoConfig(0xFF);
  systick_init();

  GpioClrRegBits(GPIO_A_IE, GPIOA12);
  GpioSetRegBits(GPIO_A_OE, GPIOA12);

  GpioClrRegBits(GPIO_C_IE, GPIOC13);
  GpioSetRegBits(GPIO_C_OE, GPIOC13);
  GpioClrRegBits(GPIO_C_IE, GPIOC14);
  GpioSetRegBits(GPIO_C_OE, GPIOC14);

  while (1) {
    GpioSetRegBits(GPIO_A_OUT, GPIOA12);
    delay_ms(500);
    GpioClrRegBits(GPIO_A_OUT, GPIOA12);
    delay_ms(500);
  }
  debug_init();

  for (;;) {
    debug_print("1");
    debug_print("\r\n");
    for (volatile uint32_t i = 0; i < 2000000; i++)
      ;
  }

  debug_println("before gRedrawScreen");

  while (1) {
    GpioSetRegBits(GPIO_A_OUT, GPIOA12);
    delay_ms(500);
    GpioClrRegBits(GPIO_A_OUT, GPIOA12);
    delay_ms(500);
  }
  ST7565_Init();

  ST7565_FillScreen(0xFF); /* все пиксели включить */
  ST7565_Blit();

  while (1) {
    GpioSetRegBits(GPIO_A_OUT, GPIOA12);
    delay_ms(500);
    GpioClrRegBits(GPIO_A_OUT, GPIOA12);
    delay_ms(500);
  }
}
