#include "bands.h"

#include "../misc.h"

/* Стартовый набор. Сначала узкие радиолюбительские и КВ-вещательные
 * пресеты (BANDS_FindByFreq берёт первое совпадение, поэтому 2m/70cm
 * перекрывают широкие VHF/UHF), затем общий план УКВ/ДМВ.
 * HF ниже 18 МГц идёт через апконвертер (RX1=гетеродин), а сканер
 * работает на двух независимых BK, поэтому такие пресеты — только для
 * настройки (scan=false); в скан их не пускает BANDS_ToggleScan.
 * step — индекс RADIO_StepF10(): 3=1k, 5=5k, 10=12.5k. */
static ScanBand s_bands[BAND_LIST_MAX] = {
    {"160m", 1800u * KHZ, 2000u * KHZ, 3u, false},
    {"120m", 2300u * KHZ, 2495u * KHZ, 5u, false},
    {"90m", 3200u * KHZ, 3400u * KHZ, 5u, false},
    {"80m", 3500u * KHZ, 3800u * KHZ, 3u, false},
    {"75m", 3900u * KHZ, 4000u * KHZ, 5u, false},
    {"60m", 5351u * KHZ, 5367u * KHZ, 3u, false},
    {"49m", 5900u * KHZ, 6200u * KHZ, 5u, false},
    {"40m", 7000u * KHZ, 7200u * KHZ, 3u, false},
    {"41m", 7200u * KHZ, 7450u * KHZ, 5u, false},
    {"31m", 9400u * KHZ, 9900u * KHZ, 5u, false},
    {"30m", 10100u * KHZ, 10150u * KHZ, 3u, false},
    {"25m", 11600u * KHZ, 12100u * KHZ, 5u, false},
    {"22m", 13570u * KHZ, 13870u * KHZ, 5u, false},
    {"20m", 14000u * KHZ, 14350u * KHZ, 3u, false},
    {"19m", 15100u * KHZ, 15800u * KHZ, 5u, false},
    {"16m", 17480u * KHZ, 17900u * KHZ, 5u, false},
    {"17m", 18068u * KHZ, 18168u * KHZ, 3u, false},
    {"15m", 21000u * KHZ, 21450u * KHZ, 3u, false},
    {"13m", 21450u * KHZ, 21850u * KHZ, 5u, false},
    {"12m", 24890u * KHZ, 24990u * KHZ, 3u, false},
    {"11m", 25600u * KHZ, 26100u * KHZ, 5u, false},
    {"10m", 28000u * KHZ, 29700u * KHZ, 10u, false},
    {"6m", 50u * MHZ, 54u * MHZ, 10u, false},
    {"2m", 144u * MHZ, 146u * MHZ, 10u, false},
    {"70cm", 430u * MHZ, 440u * MHZ, 10u, false},
    {"AIR", 108u * MHZ, 136u * MHZ, 11u, false},
    {"VHF", 136u * MHZ, 174u * MHZ, 10u, true},
    {"LOW", 174u * MHZ, 350u * MHZ, 11u, false},
    {"350", 350u * MHZ, 400u * MHZ, 11u, false},
    {"UHF", 400u * MHZ, 470u * MHZ, 11u, true},
    {"600", 470u * MHZ, 580u * MHZ, 11u, false},
    {"800", 760u * MHZ, 1000u * MHZ, 11u, false},
    {"1300", 1000u * MHZ, 1300u * MHZ, 11u, false},
};

/* Список инициализируется пресетами, остальные слоты до BAND_LIST_MAX
 * остаются пустыми (name[0] == 0) и в UI/скане не участвуют. */
uint8_t BANDS_Count(void) {
  uint8_t n = 0;
  while (n < BAND_LIST_MAX && s_bands[n].name[0])
    n++;
  return n;
}

ScanBand *BANDS_Get(uint8_t i) {
  return i < BANDS_Count() ? &s_bands[i] : &s_bands[0];
}

int8_t BANDS_FindByFreq(uint32_t f10) {
  uint8_t n = BANDS_Count();
  for (uint8_t i = 0; i < n; i++) {
    if (f10 >= s_bands[i].start && f10 <= s_bands[i].end)
      return (int8_t)i;
  }
  return -1;
}

/* КВ ниже 18 МГц принимается только через апконвертер: RX1 работает
 * гетеродином, второй тракт сканера занят, параллельный скан невозможен.
 * Такие пресеты — только для настройки VFO. */
static bool scan_allowed(const ScanBand *b) {
  return b->start >= 18u * MHZ;
}

uint8_t BANDS_CollectScan(uint8_t *out, uint8_t max) {
  uint8_t n = 0;
  uint8_t cnt = BANDS_Count();
  for (uint8_t i = 0; i < cnt && n < max; i++) {
    if (s_bands[i].scan && scan_allowed(&s_bands[i]))
      out[n++] = i;
  }
  return n;
}

void BANDS_ToggleScan(uint8_t i) {
  if (i >= BANDS_Count() || !scan_allowed(&s_bands[i]))
    return;
  s_bands[i].scan = !s_bands[i].scan;
}
