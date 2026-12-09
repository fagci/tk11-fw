#ifndef APP_SCAN_H
#define APP_SCAN_H

#include "../driver/keyboard.h"
#include "type.h"

/* Двухприёмниковый сканер: A (RX0) непрерывно сканирует, B (RX1) слушает
 * последнюю находку и закрывается по noise <= 46. */
bool SCAN_Start(void);
void SCAN_Stop(void);
void SCAN_Capture(void);
bool SCAN_IsActive(void);
void SCAN_Update(void);
void SCAN_HandleKey(KEY_Code_t key, KEY_State_t event);
void SCAN_Render(void);

#endif /* APP_SCAN_H */
