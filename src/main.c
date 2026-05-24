#include "type.h"
#include <stdint.h>

#include "cache.h"
#include "clk.h"
#include "gpio.h"
#include "watchdog.h"

/* SysTick registers (Cortex-M3 core, всегда по этим адресам) */
#define SYST_CSR (*(volatile uint32_t *)0xE000E010)
#define SYST_RVR (*(volatile uint32_t *)0xE000E014)
#define SYST_CVR (*(volatile uint32_t *)0xE000E018)

static void delay_ms(uint32_t ms) {
  SYST_RVR = 48000 - 1; // 48 МГц → 48000 тиков = 1 мс
  SYST_CVR = 0;
  SYST_CSR = 0x5; // enable, CPU clock, без прерывания
  while (ms--) {
    while (!(SYST_CSR & (1 << 16)))
      ; // ждём COUNTFLAG
  }
  SYST_CSR = 0;
}


int main(void)
{
    WdgDis();
    ClkModuleGateEn(GPIO_CLK_GATE_EN);
    GpioSwIoConfig(0xFF);

    GpioClrRegBits(GPIO_A_IE, GPIOA12);
    GpioSetRegBits(GPIO_A_OE, GPIOA12);

    while (1) {
        GpioSetRegBits(GPIO_A_OUT, GPIOA12);
        delay_ms(500);
        GpioClrRegBits(GPIO_A_OUT, GPIOA12);
        delay_ms(500);
    }
}
