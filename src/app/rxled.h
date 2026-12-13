#ifndef APP_RXLED_H
#define APP_RXLED_H

#include "type.h"

/* Зелёный RX_LED: net SWSCK/RX_LED = GPIOC13 (pin 2 МК), рядом с фонарём
 * (C14). Пин освобождается из SW-функции вызовом GpioSwIoConfig(0xFF),
 * который уже делает TORCH_Init, поэтому RXLED_Init звать после него. */
void RXLED_Init(void);
void RXLED_Set(bool on);

#endif /* APP_RXLED_H */
