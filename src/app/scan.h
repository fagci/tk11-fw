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

/* Тюнинг сканера (из UART-консоли): выдержка на частоте, пауза до
 * подтверждения, запас над плавающим порогом. */
uint32_t SCAN_Dwell(void);
uint32_t SCAN_Confirm(void);
uint16_t SCAN_Margin(void);
void SCAN_SetDwell(uint32_t us);
void SCAN_SetConfirm(uint32_t ms);
void SCAN_SetMargin(uint16_t m);

#endif /* APP_SCAN_H */
