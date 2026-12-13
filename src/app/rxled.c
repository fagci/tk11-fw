#include "rxled.h"

#include "gpio.h"

/* Полярность RX_LED на плате: 1 — высокий уровень зажигает (как фонарь на
 * соседнем C14), 0 — низкий. Если LED ведёт себя инверсно — поменять здесь. */
#define RXLED_ON_LEVEL 1

static bool s_on;

static void drive(bool on) {
  GpioClrRegBits(GPIO_C_IE, GPIOC13);
  GpioSetRegBits(GPIO_C_OE, GPIOC13);
  GpioClrRegBits(GPIO_C_OUTDS, GPIOC13);
#if RXLED_ON_LEVEL
  if (on)
    GpioSetRegBits(GPIO_C_OUT, GPIOC13);
  else
    GpioClrRegBits(GPIO_C_OUT, GPIOC13);
#else
  if (on)
    GpioClrRegBits(GPIO_C_OUT, GPIOC13);
  else
    GpioSetRegBits(GPIO_C_OUT, GPIOC13);
#endif
}

void RXLED_Init(void) {
  drive(false);
  s_on = false;
}

void RXLED_Set(bool on) {
  if (on == s_on)
    return;
  drive(on);
  s_on = on;
}
