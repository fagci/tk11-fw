#ifndef APP_VFOMENU_H
#define APP_VFOMENU_H

#include "../driver/keyboard.h"
#include "type.h"

/* Меню радио (аналог VFO Params из k1-fw): параметры активного тракта.
 * Открывается коротким MENU в VFO, рисуется поверх экрана VFO. */
void VFOMENU_Open(void);
void VFOMENU_Close(void);
bool VFOMENU_Active(void);
void VFOMENU_HandleKey(KEY_Code_t key, KEY_State_t event);
void VFOMENU_Render(void);

#endif /* end of include guard: APP_VFOMENU_H */
