#ifndef APP_BANDS_H
#define APP_BANDS_H

#include "type.h"

#define BAND_NAME_LEN 8
#define BAND_LIST_MAX 36

/* Редактируемый список диапазонов (пока в RAM). step — индекс в таблице
 * RADIO_StepF10/RADIO_StepName; scan — участие в мультидиапазонном скане. */
typedef struct {
  char name[BAND_NAME_LEN];
  uint32_t start; /* f10 */
  uint32_t end;   /* f10, включительно */
  uint8_t step;
  bool scan;
} ScanBand;

uint8_t BANDS_Count(void);
ScanBand *BANDS_Get(uint8_t i);
int8_t BANDS_FindByFreq(uint32_t f10);
uint8_t BANDS_CollectScan(uint8_t *out, uint8_t max);
void BANDS_ToggleScan(uint8_t i);

#endif /* APP_BANDS_H */
