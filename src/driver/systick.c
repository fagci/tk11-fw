#include "systick.h"

#define SYST_CSR (*(volatile uint32_t *)0xE000E010)
#define SYST_RVR (*(volatile uint32_t *)0xE000E014)
#define SYST_CVR (*(volatile uint32_t *)0xE000E018)

static volatile uint32_t ms_ticks __attribute__((section(".critical"))) = 0;

/* Тот же тик нужен SDK-таймаутам (timeout.o): TimeOutSet/IsTimeOut
   читают gSysTick, который инкрементит weak-функция systick_interrupt.
   Без этого таймауты вроде ClkUseOsc32kCheckRc48m не истекают никогда. */
extern void systick_interrupt(void) __attribute__((weak));

void SysTick_Handler(void) {
  ms_ticks++;
  if (systick_interrupt)
    systick_interrupt();
}

uint32_t systick_ms(void) { return ms_ticks; }

void delay_ms(uint32_t ms) {
  uint32_t start = ms_ticks;
  while ((ms_ticks - start) < ms)
    ;
}

void systick_init(void) {
  SYST_RVR = 48000 - 1; /* 48MHz RC clock */
  SYST_CVR = 0;
  SYST_CSR = 0x7;
}
