#ifndef APP_SETTINGS_H
#define APP_SETTINGS_H

#include "../driver/keyboard.h"
#include "type.h"

/* Главное меню (аналог Settings из k1-fw) для приёмной части TK11.
 * Значения хранятся в профильных модулях (radio/scan/torch/st7565), само
 * меню только читает и меняет их. */
void SETTINGS_Init(void);
uint8_t SETTINGS_Contrast(void);

void SETTINGS_Open(void);
void SETTINGS_Close(void);
bool SETTINGS_Active(void);
void SETTINGS_HandleKey(KEY_Code_t key, KEY_State_t event);
void SETTINGS_Render(void);

#endif /* end of include guard: APP_SETTINGS_H */
