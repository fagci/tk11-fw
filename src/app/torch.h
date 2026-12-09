#ifndef APP_TORCH_H
#define APP_TORCH_H

#include "type.h"

/* Фонарь: три белых LED через Q401, управление — GPIOC14 (pin 3, net LED).
 * По умолчанию пин подтянут вверх, поэтому при старте явно гасим. */
void TORCH_Init(void);
void TORCH_Set(bool on);
bool TORCH_Toggle(void);
bool TORCH_IsOn(void);

#endif /* APP_TORCH_H */
