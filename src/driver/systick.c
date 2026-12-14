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
  /* .critical — NOLOAD и Reset_Handler её не обнуляет, поэтому ms_ticks после
   * холодного старта (и после soft reset) содержит мусор/время прошлой
   * прошивки. Абсолютные сравнения вида `now - 0` из-за этого ломаются:
   * у значения с установленным битом 31 разность отрицательна, и, например,
   * периодическая перерисовка сканера не срабатывает. Счётчик — наш, его
   * можно и нужно начинать с нуля. */
  ms_ticks = 0;
  SYST_RVR = 48000 - 1; /* 48MHz system clock (96M / 2) */
  SYST_CVR = 0;
  SYST_CSR = 0x7;
}
