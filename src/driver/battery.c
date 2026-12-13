#include "battery.h"
#include "adc.h"
#include <stdint.h>

/* B25 = ADC_CHANNEL_B25. На плате это узел VBATSEN/FLASH_CS: делитель
 * SB -> R408 100K -> пин -> R409 20K -> GND, т.е. на пине SB/6.
 *
 * Пин общий с FLASH_CS, поэтому держим его в аналоговом режиме (high-Z):
 * внешний делитель сам задаёт уровень, ничего снаружи не тянем. Рабочая
 * NOR-флешка идёт по отдельной шине FSH (ROM-рутина SpiFlash*), этот пин
 * в ней не участвует.
 *
 * Абсолютное измерение (мВ) не зависит от VDD33 благодаря калибровке
 * SAR ADC по LDOIN — см. SarAdcLdoinVolInit() в BATTERY_Init(). */
#define BAT_DIV_TOP 100000u /* R408 */
#define BAT_DIV_BOT 20000u  /* R409 */

/* Кривая разряда 2S Li-ion (7.2 В), единицы — 10 мВ, как в k1-fw
 * (BAT_2200): от полного 8.40 В к пустому 6.00 В, линейная интерполяция. */
static const uint16_t VOLT2PCT[][2] = {
    {840, 100}, {800, 90}, {784, 80}, {768, 70}, {756, 60}, {748, 50},
    {742, 40},  {738, 30}, {732, 20}, {720, 10}, {600, 0},
};
#define VOLT2PCT_N (sizeof(VOLT2PCT) / sizeof(VOLT2PCT[0]))

uint16_t gBatteryVoltage = 0;
uint8_t gBatteryPercent = 0;

/* Калибровка этого экземпляра по эталону 7.05 В (пин ≈1166 мВ):
 * 1166*6 = 6996 мВ на пакете, 7050/6996*1000 ≈ 1008. */
#define BAT_CAL_PERMILLE_DEFAULT 1008u
static uint16_t s_cal_permille = BAT_CAL_PERMILLE_DEFAULT; /* 1000 = без поправки */
static uint16_t s_avg10 = 0;

uint8_t BATTERY_VoltsToPercent(uint16_t v10mv) {
  for (uint8_t i = 1; i < VOLT2PCT_N; i++) {
    if (v10mv >= VOLT2PCT[i][0]) {
      uint32_t v1 = VOLT2PCT[i - 1][0];
      uint32_t p1 = VOLT2PCT[i - 1][1];
      uint32_t v2 = VOLT2PCT[i][0];
      uint32_t p2 = VOLT2PCT[i][1];
      uint32_t p = p2 + ((uint32_t)(v10mv - v2) * (p1 - p2)) / (v1 - v2);
      return (uint8_t)(p > 100u ? 100u : p);
    }
  }
  return 0;
}

/* Сырое напряжение на пине в мВ (абсолютное, калибровка по LDOIN). */
uint16_t BATTERY_RawMv(void) {
  return SarAdcGetGpioVoltage(ADC_CHANNEL_B25);
}

void BATTERY_Init(void) {
  /* Калибровка опорного напряжения SAR ADC — обязательна для абсолютного
   * измерения батареи (SarAdcGetGpioVoltage). Вызывается один раз. */
  SarAdcLdoinVolInit();
  /* B25 в аналог (high-Z). Делитель задаёт уровень сам. */
  SarAdcGpioSel(ADC_CHANNEL_B25);
  BATTERY_Update();
}

void BATTERY_Update(void) {
  uint32_t pin_mv = BATTERY_RawMv();
  /* пин = SB/6 -> пакет = пин * (R408+R409)/R409. Держим мВ до поправки,
   * иначе раннее деление на 10 теряет 10 мВ и калибровка уезжает. */
  uint32_t mv = pin_mv * (BAT_DIV_TOP + BAT_DIV_BOT) / BAT_DIV_BOT;
  mv = mv * s_cal_permille / 1000u;
  uint32_t v10 = (mv + 5u) / 10u;
  if (v10 > 2000u) /* защита от мусора в первые мВ после старта */
    v10 = 2000u;

  /* Сглаживание как в k1-fw: batAvg -= (batAvg - v)/7. */
  if (s_avg10 == 0)
    s_avg10 = (uint16_t)v10;
  else
    s_avg10 = (uint16_t)((int32_t)s_avg10 +
                         ((int32_t)v10 - (int32_t)s_avg10) / 7);

  gBatteryVoltage = s_avg10;
  gBatteryPercent = BATTERY_VoltsToPercent(s_avg10);
}

void BATTERY_Calibrate(uint32_t target_mv) {
  uint32_t pin_mv = BATTERY_RawMv();
  if (!pin_mv || !target_mv)
    return;
  uint32_t mv = pin_mv * (BAT_DIV_TOP + BAT_DIV_BOT) / BAT_DIV_BOT;
  if (!mv)
    return;
  uint32_t cal = (target_mv * 1000u + mv / 2u) / mv;
  if (cal < 100u || cal > 5000u)
    return;
  s_cal_permille = (uint16_t)cal;
  s_avg10 = 0; /* следующее обновление — уже с новой поправкой */
  BATTERY_Update();
}

uint16_t BATTERY_Calibration(void) { return s_cal_permille; }
