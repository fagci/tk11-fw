#ifndef APP_SAVE_H
#define APP_SAVE_H

#include "radio.h"
#include "type.h"

/* Задержка записи после последнего изменения — как SETTINGS_MarkDirty/
 * RADIO_CheckAndSaveVFO в k1-fw (1 с для настроек, 2 с для VFO). Здесь одна
 * общая: всё состояние пишется одним блоком. Записи дописываются в сектор
 * по 64 байта; erase — только когда сектор (4 КБ, ~64 записи) заполнился. */
#define SAVE_DELAY_MS 1000u

/* Всё, что переживает выключение питания. Torch и sql_open не сохраняются:
 * фонарь при старте должен быть погашен, а шумодав — состоянием тракта. */
typedef struct {
  uint8_t contrast;
  uint8_t bl_max; /* BL max, 0..BL_MAX_LEVEL */
  uint8_t bl_min; /* BL min, 0..BL_MAX_LEVEL */
  uint8_t bl_time;
  uint8_t bl_sql;
  uint8_t rssi_updates;
  uint8_t multiwatch;

  uint8_t scan_need;
  uint8_t scan_noise;
  uint8_t scan_glitch;
  uint8_t scan_margin;

  uint32_t scan_dwell;
  uint32_t scan_confirm;

  Vfo vfo[2];
  uint8_t active_vfo;
} SaveData;

void SAVE_Init(void);
bool SAVE_Load(SaveData *out);
void SAVE_Cancel(void);
void SAVE_MarkDirty(void);
void SAVE_Poll(uint32_t now);
void SAVE_Now(void);

/* Консоль: состояние хранилища, тест записи, дамп текущего снимка. */
void SAVE_Info(void);
void SAVE_Test(void);
void SAVE_Print(void);

#endif /* end of include guard: APP_SAVE_H */
