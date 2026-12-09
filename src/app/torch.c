#include "torch.h"

#include "gpio.h"

static bool s_on;

static void config_pin(void) {
  GpioClrRegBits(GPIO_C_IE, GPIOC14);
  GpioSetRegBits(GPIO_C_OE, GPIOC14);
  GpioClrRegBits(GPIO_C_OUTDS, GPIOC14);
}

void TORCH_Init(void) {
  /* C14 по умолчанию занят SWDIO (функция SW); возвращаем C12/C13/C14 в GPIO,
   * иначе запись в OE/OUT игнорируется и фонарь остаётся в состоянии pull-up. */
  GpioSwIoConfig(0xFF);
  config_pin();
  GpioClrRegBits(GPIO_C_OUT, GPIOC14);
  s_on = false;
}

void TORCH_Set(bool on) {
  config_pin();
  if (on)
    GpioSetRegBits(GPIO_C_OUT, GPIOC14);
  else
    GpioClrRegBits(GPIO_C_OUT, GPIOC14);
  s_on = on;
}

bool TORCH_Toggle(void) {
  TORCH_Set(!s_on);
  return s_on;
}

bool TORCH_IsOn(void) { return s_on; }
