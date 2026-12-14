#ifndef APP_RADIO_H
#define APP_RADIO_H

#include "type.h"

/* Модуляции, доступные на BK4829 (как chn_demode_Items в стоковом CPS). */
typedef enum {
  RADIO_MOD_AM = 0,
  RADIO_MOD_FM,
  RADIO_MOD_USB,
  RADIO_MOD_LSB,
  RADIO_MOD_COUNT,
} RadioMod;

/* Радиочастотные фильтры переднего плана (ключи REG_33). */
typedef enum {
  RF_SW_MW = 0,
  RF_30,
  RF_50,
  RF_150,
  RF_430,
  RF_600,
  RF_800,
  RF_COUNT,
} RfFilter;

/* Один независимый тракт: VFO A = RX0/CS0, VFO B = RX1/CS1. */
typedef struct {
  uint32_t f10;  /* частота в единицах 10 Гц */
  uint8_t filter; /* RfFilter, вручную кнопкой BAND */
  uint8_t mod;    /* RadioMod */
  uint8_t bw;     /* BK4819_FilterBandwidth_t */
  uint8_t step;   /* индекс в таблице шагов */
  uint8_t gain;   /* индекс усиления/ATT BK4819 */
  uint8_t sql_value; /* порог аппаратного шумодава 0..11 */
  bool sql_open;  /* шумодав (AF mute) */
} Vfo;

extern Vfo gVfo[2];
extern uint8_t gActiveVfo;

void RADIO_Init(void);
/* Восстановление сохранённых VFO (после RADIO_Init): проверяет значения и
 * применяет оба тракта. */
void RADIO_Restore(const Vfo *a, const Vfo *b, uint8_t active);
/* Полная настройка обоих трактов. */
void RADIO_Apply(void);
/* Перестройка только активного тракта (шаг, ввод частоты). */
void RADIO_Retune(void);

void RADIO_NextStep(int8_t dir);
void RADIO_NextFilter(int8_t dir); /* BAND */
void RADIO_NextMod(void);
void RADIO_NextBandwidth(void);
void RADIO_NextStepSize(void);
void RADIO_NextReceiver(void);     /* A/B */
void RADIO_ToggleSquelch(uint8_t vfo);
bool RADIO_TuneTo(uint32_t f10);

/* Прямая установка параметров активного VFO (меню радио). */
void RADIO_SetMod(uint8_t mod);
void RADIO_SetBandwidth(uint8_t bw);
void RADIO_SetStep(uint8_t step);
uint8_t RADIO_SquelchValue(void);
void RADIO_SetSquelchValue(uint8_t v);
uint8_t RADIO_GainIndex(void);
void RADIO_SetGainIndex(uint8_t idx);

void RADIO_Poll(void);
/* Отключение периодического опроса RSSI и перерисовки экрана. */
void RADIO_ToggleRssiUpdates(void);
void RADIO_SetRssiUpdates(bool on);
bool RADIO_RssiUpdatesEnabled(void);
uint16_t RADIO_RssiRawAt(uint8_t vfo);
uint8_t RADIO_NoiseAt(uint8_t vfo);
uint8_t RADIO_GlitchAt(uint8_t vfo);
int16_t RADIO_RssiDbmAt(uint8_t vfo);
/* Открытие шумодава по флагу RX чипа (BK4819 REG_0C bit1) — как k1-fw
 * RADIO_CheckSquelch (аппаратный порог чипа, а не UI-флаг sql_open). */
bool RADIO_SquelchOpen(uint8_t i);

/* Сканер: управление отдельным трактом без полного RADIO_Apply(). */
void RADIO_VfoTune(uint8_t vfo, uint32_t f10);
/* Автофильтр переднего плана для частоты (пишет REG_33 только при смене). */
void RADIO_VfoAutoFilter(uint8_t vfo, uint32_t f10);
void RADIO_VfoSetAudio(uint8_t vfo, bool on);
/* Пересчитать AUDIO_PA_EN по текущим источникам звука (BK/RDA). */
void RADIO_RefreshAudio(void);
void RADIO_VfoSetFilter(uint8_t vfo, uint8_t filter);
uint16_t RADIO_VfoRssi(uint8_t vfo);
void RADIO_VfoMeasure(uint8_t vfo, uint16_t *rssi, uint8_t *noise,
                      uint8_t *glitch);

/* Мультидиапазонный скан: подготовить оба тракта (выход из КВ-режима,
 * FM/12k, mute) и применить выбранный в VFO диапазон. */
void RADIO_ScanPrepare(void);
void RADIO_ApplyBand(uint32_t f10, uint8_t step_idx);
/* Лучший RF-фильтр для частоты на конкретном приёмнике. */
uint8_t RADIO_ScanFilter(uint8_t vfo, uint32_t f10);

uint32_t RADIO_Freq(void);
uint32_t RADIO_StepF10(void);
uint32_t RADIO_StepF10At(uint8_t step);
uint8_t RADIO_StepCount(void);

const char *RADIO_BandName(void);
const char *RADIO_ModName(uint8_t mod);
const char *RADIO_BandwidthName(uint8_t bw);
const char *RADIO_StepName(uint8_t step);
const char *RADIO_FilterName(uint8_t filter);

/* Активный VFO сейчас обслуживает RDA5807 (FM 76..108 МГц). */
bool RADIO_IsRda(void);
/* Активный VFO в КВ-режиме: RX1 занят гетеродином (TX), сканировать нельзя. */
bool RADIO_HfActive(void);
/* КВ-тракт: RX0 на ПЧ, RX1-гетеродин на f + ПЧ (для анализатора). */
void RADIO_HfTune(uint32_t f10);
/* Лёгкая перестройка КВ: только RX1-гетеродин (RX0 остаётся на ПЧ/AM).
 * Для сканера КВ-вещания; требует уже включённого КВ-режима. */
void RADIO_HfScanTune(uint32_t f10);
void RADIO_HfSetAudio(bool on);

/* Multiwatch: выключен — по AF слушаем только активный VFO (неактивный
 * глушится, его sql_open не трогается); включён — оба тракта по своим
 * шумодавам. Переключение долгим MENU в VFO. */
bool RADIO_MultiwatchOn(void);
void RADIO_SetMultiwatch(bool on);

/* Неактивный BK-тракт гасится (REG_30=0), если не участвует в VFO.
 * RADIO_ForceReceiver держит тракт включённым для панорамы; RADIO_ReceiverOn —
 * программный признак питания, RADIO_ReceiverReg30 — реальное значение
 * регистра для диагностики по UART. */
void RADIO_ForceReceiver(uint8_t i, bool on);
bool RADIO_ReceiverOn(uint8_t i);
uint16_t RADIO_ReceiverReg30(uint8_t i);
uint16_t RADIO_ReceiverReg(uint8_t i, uint8_t reg);
bool RADIO_PaOn(void);

#endif /* APP_RADIO_H */
