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
  bool sql_open;  /* шумодав (AF mute) */
} Vfo;

extern Vfo gVfo[2];
extern uint8_t gActiveVfo;

void RADIO_Init(void);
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

void RADIO_Poll(void);
/* Отключение периодического опроса RSSI и перерисовки экрана. */
void RADIO_ToggleRssiUpdates(void);
bool RADIO_RssiUpdatesEnabled(void);
uint16_t RADIO_RssiRawAt(uint8_t vfo);
int16_t RADIO_RssiDbmAt(uint8_t vfo);

/* Сканер: управление отдельным трактом без полного RADIO_Apply(). */
void RADIO_VfoTune(uint8_t vfo, uint32_t f10);
void RADIO_VfoSetAudio(uint8_t vfo, bool on);
uint16_t RADIO_VfoRssi(uint8_t vfo);
/* Границы/шаг/фильтр текущего диапазона для сканирования (только 136-470 МГц). */
bool RADIO_ScanRange(uint32_t f10, uint32_t *start, uint32_t *end,
                     uint8_t *step_idx, uint8_t *filter);

uint32_t RADIO_Freq(void);
uint32_t RADIO_StepF10(void);
uint32_t RADIO_StepF10At(uint8_t step);
uint8_t RADIO_StepCount(void);

const char *RADIO_BandName(void);
const char *RADIO_ModName(uint8_t mod);
const char *RADIO_BandwidthName(uint8_t bw);
const char *RADIO_StepName(uint8_t step);
const char *RADIO_FilterName(uint8_t filter);


#endif /* APP_RADIO_H */
