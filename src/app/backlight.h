#ifndef APP_BACKLIGHT_H
#define APP_BACKLIGHT_H

#include "type.h"

/* Подсветка LCD (A12) с ШИМ-диммированием как BL max/min в k1-fw.
 * Уровень яркости 0..BL_MAX_LEVEL: 0 — выключено, BL_MAX_LEVEL — полный.
 * Несущая ~22.7 кГц (таймер TIMER1, шаг 11 мкс, 4 фазы) — выше звукового
 * диапазона, чтобы не слышать писк ШИМ. */
#define BL_MAX_LEVEL 4

void BL_Init(void);

/* Ярко + перезапуск таймера (нажатие клавиши / открытие шумодава). */
void BL_Activity(void);
/* Притушить до BL min (тайм-аут / закрытие шумодава в режиме Open). */
void BL_TurnOff(void);
/* Раз в 500 мс из главного цикла: отсчёт BL time, затем притухание. */
void BL_Poll(uint32_t now_ms);
/* Реакция на изменение шумодава (BL SQL mode: Off/On/Open). */
void BL_OnSquelch(bool open);

uint8_t BL_GetMax(void);
void BL_SetMax(uint8_t level);
uint8_t BL_GetMin(void);
void BL_SetMin(uint8_t level);

uint8_t BL_GetTime(void);
void BL_SetTime(uint8_t idx);
const char *BL_TimeName(uint8_t idx);

uint8_t BL_GetSqlMode(void);
void BL_SetSqlMode(uint8_t mode);
const char *BL_SqlModeName(uint8_t mode);

/* Диагностика для консоли. */
void BL_Print(void);

#endif /* end of include guard: APP_BACKLIGHT_H */
