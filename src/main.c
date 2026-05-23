#include "gpio.h"

static void delay_ms(uint32_t ms)
{
    volatile uint32_t n = (48000 / 5) * ms;
    while (n--) {}
}

int main(void)
{
    /* PC14 по умолчанию занят SWD (PC12/13/14) — освобождаем */
    GpioSwIoConfig(0xFF);

    /* PC14 как цифровой выход */
    GpioClrRegBits(GPIO_C_IE, GPIOC14);
    GpioSetRegBits(GPIO_C_OE, GPIOC14);

    while (1) {
        GpioSetRegBits(GPIO_C_OUT, GPIOC14);
        delay_ms(500);
        GpioClrRegBits(GPIO_C_OUT, GPIOC14);
        delay_ms(500);
    }
}
