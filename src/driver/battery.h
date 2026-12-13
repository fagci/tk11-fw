#ifndef __BATTERY_H__
#define __BATTERY_H__

#include <stdint.h>

/* Батарея 2S Li-ion (7.2 В) через делитель на B25 (ADC-канал 8).
 * gBatteryVoltage — в единицах 10 мВ (720 = 7.20 В), как в k1-fw. */
extern uint16_t gBatteryVoltage;
extern uint8_t gBatteryPercent;

void BATTERY_Init(void);
void BATTERY_Update(void);

/* Сырое напряжение на пине (мВ) — для калибровки/диагностики. */
uint16_t BATTERY_RawMv(void);

/* Калибровка по эталону: подогнать коэффициент так, чтобы текущее
 * напряжение пакета совпало с target_mv (например 7800). */
void BATTERY_Calibrate(uint32_t target_mv);
uint16_t BATTERY_Calibration(void);

uint8_t BATTERY_VoltsToPercent(uint16_t v10mv);

#endif /* end of include guard: __BATTERY_H__ */
