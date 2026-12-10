#include "bands.h"

#include "../misc.h"

/* Стартовый набор: только УКВ/ДМВ, чтобы сканер не попадал в КВ-тракт
 * (там RX1 работает гетеродином и не может сканировать второй диапазон).
 * Имена можно будет менять текстовым редактором позже. */
static ScanBand s_bands[BAND_LIST_MAX] = {
    {"AIR", 108u * MHZ, 136u * MHZ, 11u, false},
    {"VHF", 136u * MHZ, 174u * MHZ, 10u, true},
    {"LOW", 174u * MHZ, 350u * MHZ, 11u, false},
    {"350", 350u * MHZ, 400u * MHZ, 11u, false},
    {"UHF", 400u * MHZ, 470u * MHZ, 11u, true},
    {"600", 470u * MHZ, 580u * MHZ, 11u, false},
    {"800", 760u * MHZ, 1000u * MHZ, 11u, false},
    {"1300", 1000u * MHZ, 1300u * MHZ, 11u, false},
};

static const uint8_t s_count = (uint8_t)ARRAY_SIZE(s_bands);

uint8_t BANDS_Count(void) { return s_count; }

ScanBand *BANDS_Get(uint8_t i) { return i < s_count ? &s_bands[i] : &s_bands[0]; }

int8_t BANDS_FindByFreq(uint32_t f10) {
  for (uint8_t i = 0; i < s_count; i++) {
    if (f10 >= s_bands[i].start && f10 <= s_bands[i].end)
      return (int8_t)i;
  }
  return -1;
}

uint8_t BANDS_CollectScan(uint8_t *out, uint8_t max) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < s_count && n < max; i++) {
    if (s_bands[i].scan)
      out[n++] = i;
  }
  return n;
}

void BANDS_ToggleScan(uint8_t i) {
  if (i < s_count)
    s_bands[i].scan = !s_bands[i].scan;
}
