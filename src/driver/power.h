#ifndef __POWER_H__
#define __POWER_H__

#include "type.h"

/* Перевести ядро с DPLL на RC48 МГц и погасить DPLL.
 * Делитель сбрасывается в 1, чтобы SysTick/UART/SPI остались на 48 МГц.
 * Возвращает true, если после переключения выбран RC. */
bool POWER_DpllOff(void);

#endif
