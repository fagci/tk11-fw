#ifndef APP_TEST_H
#define APP_TEST_H

#include "../driver/keyboard.h"
#include "type.h"

/* "TESTING": приёмники управляются напрямую, без VFO/сканера/loot.
 * Нужно для чистых замеров: RSSI/noise/glitch на заданной частоте,
 * перебор диапазона с замером скорости. */

bool TEST_Enter(void);
void TEST_Exit(void);
bool TEST_Active(void);

void TEST_Update(void);            /* опрос обоих трактов раз в ~500 мс */
bool TEST_TakeDirty(void);
void TEST_Render(void);
void TEST_HandleKey(KEY_Code_t key, KEY_State_t event);

void TEST_Tune(uint8_t vfo, uint32_t f10);
void TEST_RetuneCal(uint8_t vfo);
void TEST_Measure(uint8_t vfo, bool print);
void TEST_SetFilter(uint8_t vfo, int8_t filter); /* -1: авто по частоте */
void TEST_SetReport(bool on);
bool TEST_Report(void);

uint32_t TEST_Dwell(void);
void TEST_SetDwell(uint32_t us);
uint16_t TEST_Margin(void);
void TEST_SetMargin(uint16_t m);

/* Перебор [lo..hi] с шагом step_khz на текущем тракте, печать попаданий
 * (rssi >= floor + margin) и итога: шагов, мс, шагов/с. */
void TEST_Sweep(uint32_t lo, uint32_t hi, uint32_t step_khz);

#endif /* APP_TEST_H */
