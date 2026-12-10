#ifndef APP_SCAN_H
#define APP_SCAN_H

#include "../driver/keyboard.h"
#include "type.h"

/* Мультидиапазонный сканер: RX0/A и RX1/B независимо сканируют назначенные
 * диапазоны; один выбранный диапазон делится пополам. */
bool SCAN_Start(void);
void SCAN_Stop(void);
void SCAN_Capture(void);
bool SCAN_IsActive(void);
/* Активен сканер или редактор списка диапазонов (для маршрутизации клавиш). */
bool SCAN_UiActive(void);
void SCAN_OpenSelector(void);
void SCAN_Update(void);
/* true, если изменилось состояние шумодава/удержания — нужен немедленный redraw. */
bool SCAN_TakeDirty(void);
void SCAN_HandleKey(KEY_Code_t key, KEY_State_t event);
void SCAN_Render(void);

#endif /* APP_SCAN_H */
