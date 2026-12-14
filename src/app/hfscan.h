#ifndef APP_HFSCAN_H
#define APP_HFSCAN_H

#include "../driver/keyboard.h"
#include "type.h"

/* Сканер КВ-вещания (долгое 0 в VFO): проходит вещательные полосы
 * 120м..16м через апконвертер, собирает найденные станции в список и даёт
 * переключаться по ним LEFT/RIGHT. */
bool HFSCAN_Start(void);
void HFSCAN_Stop(void);
/* Оставить текущую (или выбранную) частоту в VFO и выйти. */
void HFSCAN_Capture(void);
bool HFSCAN_IsActive(void);
void HFSCAN_Update(void);
bool HFSCAN_TakeDirty(void);
void HFSCAN_HandleKey(KEY_Code_t key, KEY_State_t event);
void HFSCAN_Render(void);
void HFSCAN_PrintState(void);
void HFSCAN_PrintMarks(void);
/* Замер конкретной частоты тем же лёгким путём, что и скан (для отладки). */
void HFSCAN_Probe(uint32_t f10);
/* Порог SNR (REG_0x61): кандидат должен быть выше шумового минимума
 * сегмента полосы на margin и не ниже абсолютного минимума. */
void HFSCAN_SetSnrMargin(uint8_t margin);
uint8_t HFSCAN_SnrMargin(void);
void HFSCAN_SetSnrMin(uint8_t value);
uint8_t HFSCAN_SnrMin(void);
/* Пауза после перестройки RX1 перед замером, мс. Мало -> SNR/RSSI могут
 * отражать ещё предыдущий канал (станция «уезжает» на шаг вверх). */
void HFSCAN_SetSettle(uint16_t ms);
uint16_t HFSCAN_Settle(void);

#endif /* APP_HFSCAN_H */
