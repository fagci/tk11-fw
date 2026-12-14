#include "power.h"
#include "clk.h"
#include "debug.h"
#include "uart.h"

static uint32_t irq_save(void) {
  uint32_t p;
  __asm volatile("mrs %0, primask" : "=r"(p));
  __asm volatile("cpsid i");
  return p;
}

static void irq_restore(uint32_t p) {
  __asm volatile("msr primask, %0" ::"r"(p));
}

bool POWER_DpllOff(void) {
  if (ClkModuleClkSelGet() == 0u)
    return true;

  /* BuartInit() при DPLL считает делитель от 96 МГц. Просим 230400: делитель
   * получится вдвое меньше, и после перехода на RC48 (~48 МГц) на линии
   * останутся те же 115200. Калибровку RC (ClkUseOsc32kCheckRc48m/
   * RC48MHzTrimBy1MHz) не трогаем — на этом железе она виснет. */
  BuartInit(230400, 8, 0, 1);

  /* Прерывания выключены на время смены источника: между switch и div1
   * ядро коротко работает на RC48/2, и таймерам нельзя тикать с другим
   * делителем. После div1 снова 48 МГц. */
  uint32_t pm = irq_save();
  ClkSwitchDpllToRc(); /* FSHC -> sysclk, DPLL выключен в тактировании */
  ClkModuleDivSet(1u);
  ClkDpllClose();
  irq_restore(pm);

  debug_rx_init();

  if (ClkModuleClkSelGet() != 0u) {
    /* Переключение не удалось — вернуть прежние 115200 при DPLL. */
    BuartInit(115200, 8, 0, 1);
    debug_rx_init();
    return false;
  }
  return true;
}
