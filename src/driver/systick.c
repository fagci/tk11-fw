#include "systick.h"

#define SYST_CSR (*(volatile uint32_t *)0xE000E010)
#define SYST_RVR (*(volatile uint32_t *)0xE000E014)
#define SYST_CVR (*(volatile uint32_t *)0xE000E018)
#define NVIC_SHPR3                                                             \
  (*(volatile uint32_t *)0xE000ED20) // System Handler Priority Register 3

static volatile uint32_t ms_ticks __attribute__((section(".critical"))) = 0;

void SysTick_Handler(void) { ms_ticks++; }

void delay_ms(uint32_t ms) {
  uint32_t start = ms_ticks;
  while ((ms_ticks - start) < ms)
    ;
}

void systick_init(void) {
  SYST_RVR = 96000 - 1; // 96 МГц → 1 мс
  SYST_CVR = 0;
  NVIC_SHPR3 |= (0xFFUL << 24);
  SYST_CSR = 0x7;
}
