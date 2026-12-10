#ifndef APP_FC_H
#define APP_FC_H

#include "../driver/keyboard.h"
#include "type.h"

/* FC — частотомер на аппаратном счётчике BK4819 (REG_32) с разделением
 * работы между двумя разными чипами:
 *   RX0 = U201 BK4829 (REG_00=0x4829) — аппаратный счётчик частоты
 *        (SetScanFrequency + EnableFrequencyScanEx2), как в k1-fw;
 *   RX1 = U200 BK4819N (REG_00=0x4839) — подтверждение и прослушивание.
 * На 0x4839 скан-движок счётчика не завершается (REG_0D бит15 остаётся 1),
 * поэтому второй приёмник не считает частоту, а независимо проверяет
 * найденную: настраивается на неё и сравнивает RSSI с отстройкой +200 кГц.
 * Подтверждённый кандидат (REQUIRED_HITS попаданий подряд в пределах
 * HIT_TOL) останавливает счётчик, RX1 слушает станцию по шумодаву
 * (noise/glitch), находка пишется в loot. Пропал сигнал — счётчик снова
 * взводится. Результат (при включённой привязке, короткая 4) округляется
 * до шага диапазона. */

bool FC_Start(void);
void FC_Stop(void);
bool FC_IsActive(void);

void FC_Update(void);
bool FC_TakeDirty(void);
void FC_HandleKey(KEY_Code_t key, KEY_State_t event);
void FC_Render(void);

/* Диагностика состояния счётчика в UART (команда `fc`). */
void FC_PrintState(void);

/* Отладка счётчика: способ инициализации RX0 и его LO. */
void FC_SetMode(uint8_t mode);
void FC_SetLo(uint32_t f10);
void FC_SetFilter(uint8_t filter);
void FC_SetHz(uint16_t hz);

#endif /* APP_FC_H */
