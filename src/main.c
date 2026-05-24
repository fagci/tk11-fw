#include "type.h"
#include <stdint.h>

#include "clk.h"
#include "gpio.h"
#include "watchdog.h"

static void delay_ms(uint32_t ms) {
  volatile uint32_t n = (48000 / 5) * ms;
  while (n--) {
  }
}

int main(void) {
  WdgDis();

  ClkModuleGateEn(GPIO_CLK_GATE_EN);
  GpioSwIoConfig(0xFF);

  GpioClrRegBits(GPIO_A_IE, GPIOC12);
  GpioSetRegBits(GPIO_A_OE, GPIOC12);

  while (1) {
    GpioSetRegBits(GPIO_A_OUT, GPIOC12);
    delay_ms(50);
    GpioClrRegBits(GPIO_A_OUT, GPIOC12);
    delay_ms(50);
  }
}
