#include "panorama.h"

#include "../driver/bk4819.h"
#include "../ui/graphics.h"
#include "delay.h"
#include "misc.h"
#include "radio.h"
#include "save.h"

/* Центральная точка в массиве (нулевой сдвиг). 64 точки -> 2 px на точку
 * при ширине экрана 128. */
#define PANORAMA_CENTER (PANORAMA_POINTS / 2u)
/* Граница настройки BK4819 (как F10_MAX в radio.c). */
#define PANORAMA_F10_MAX (1300u * MHZ)

/* Пауза после перестройки перед чтением RSSI; внутри TuneTo уже есть 300 мкс
 * на VCO. Нужна, чтобы RSSI-регистр успел обновиться на новой частоте. */
#define PANORAMA_SETTLE_US 3000u

static bool s_on;
static bool s_arrow;
static uint8_t s_inactive;
static Vfo s_saved;
static uint16_t s_pts[PANORAMA_POINTS];
static uint8_t s_idx;
static uint8_t s_cursor;
static uint32_t s_center;
static uint32_t s_step;

bool PANORAMA_Active(void) { return s_on; }
bool PANORAMA_ArrowMode(void) { return s_arrow; }
uint8_t PANORAMA_Cursor(void) { return s_cursor; }

/* Частота точки i в текущем окне; может быть < 0 у нижнего края. */
static int64_t point_freq_i(uint8_t i) {
  return (int64_t)s_center +
         ((int64_t)i - (int64_t)PANORAMA_CENTER) * (int64_t)s_step;
}

static void clear_points(void) {
  for (uint8_t i = 0; i < PANORAMA_POINTS; i++)
    s_pts[i] = 0;
}

bool PANORAMA_Start(void) {
  if (s_on)
    return true;
  /* В КВ-режиме RX1 работает гетеродином в TX — сканировать им нельзя. */
  if (RADIO_HfActive())
    return false;

  s_inactive = (uint8_t)(1u - gActiveVfo);
  s_saved = gVfo[s_inactive];
  s_center = gVfo[gActiveVfo].f10;
  s_step = RADIO_StepF10();
  if (s_step == 0u)
    s_step = 1250u; /* 12.5 кГц */
  s_arrow = false;
  s_cursor = PANORAMA_CENTER;
  s_idx = 0;
  clear_points();

  /* Пока обзор включён, неактивный VFO при каждом RADIO_Apply() остаётся
   * FM/12k и без звука (иначе смена настроек активного тракта вернёт его
   * сохранённую модуляцию/полосу и испортит замер). Фильтр — по центру. */
  gVfo[s_inactive].f10 = s_center;
  gVfo[s_inactive].mod = RADIO_MOD_FM;
  gVfo[s_inactive].bw = BK4819_FILTER_BW_12k;
  gVfo[s_inactive].sql_open = false;
  /* При выключенном multiwatch неактивный тракт иначе погашен. */
  RADIO_ForceReceiver(s_inactive, true);
  RADIO_Apply();
  /* AF DAC сканирующего тракта гасим целиком: AF mute (REG_47) остаётся,
   * но полный сброс REG_30 на каждой точке иначе заново включает DAC и его
   * переходные процессы слышны в общей аудиоточке как жужжание. */
  BK4819_SelectReceiver(s_inactive);
  BK4819_ToggleAFDAC(false);
  BK4819_SelectReceiver(gActiveVfo);

  s_on = true;
  UI_RequestRedraw();
  return true;
}

void PANORAMA_Stop(void) {
  if (!s_on)
    return;
  s_on = false;
  s_arrow = false;
  /* Вернуть неактивный тракт к тому состоянию, что было до панорамы. */
  gVfo[s_inactive] = s_saved;
  RADIO_ForceReceiver(s_inactive, false);
  RADIO_Apply();
  /* AF DAC выключали на время обзора — вернуть, иначе после выхода у
   * неактивного VFO пропадёт звук. Если тракт теперь погашен (multiwatch
   * выключен и монитора нет), REG_30 трогать нельзя — это снова его включит. */
  if (RADIO_ReceiverOn(s_inactive)) {
    BK4819_SelectReceiver(s_inactive);
    BK4819_ToggleAFDAC(true);
    BK4819_SelectReceiver(gActiveVfo);
  }
  UI_RequestRedraw();
}

/* Точная точка обзора: частоту ставим, затем полностью сбрасываем тракт
 * (REG_30 = 0) и включаем RX заново (0xBFF1 с VCO-калибровкой, но без AF
 * DAC — звук этого тракта не нужен). Так RSSI/AGC не тянут хвост от
 * предыдущей частоты, а общая аудиоточка не слышит перезапуск DAC. */
#define PANORAMA_RX_ON (0xBFF1u & ~BK4819_REG_30_ENABLE_AF_DAC)

static void panorama_tune(uint8_t vfo, uint32_t f10) {
  gVfo[vfo].f10 = f10;
  BK4819_SelectReceiver(vfo);
  BK4819_SetFrequency(f10);
  BK4819_WriteRegister(BK4819_REG_30, 0x0000);
  __udelay(300);
  BK4819_WriteRegister(BK4819_REG_30, PANORAMA_RX_ON);
}

/* Перецентрировать обзор на частоте center: обнулить накопленные точки
 * и выставить RF-фильтр неактивного тракта под новую частоту. */
static void panorama_recenter(uint32_t center, uint32_t step) {
  s_center = center;
  s_step = step;
  s_cursor = PANORAMA_CENTER;
  s_idx = 0;
  clear_points();
  RADIO_VfoSetFilter(s_inactive, RADIO_ScanFilter(s_inactive, s_center));
}

void PANORAMA_ToggleArrow(void) {
  if (!s_on)
    return;
  uint32_t step = RADIO_StepF10();
  if (step == 0u)
    step = 1250u;
  /* В обе стороны обзор центрируется на текущей частоте активного VFO:
   * при входе в режим стрелки она совпадает с центром, при выходе — с той
   * точкой, куда стрелку увели. */
  s_arrow = !s_arrow;
  panorama_recenter(gVfo[gActiveVfo].f10, step);
  UI_RequestRedraw();
}

bool PANORAMA_MoveArrow(int8_t dir) {
  if (!s_on || !s_arrow)
    return false;

  int16_t c = (int16_t)s_cursor + (dir > 0 ? 1 : -1);
  if (c < 0)
    c = 0;
  if (c >= (int16_t)PANORAMA_POINTS)
    c = (int16_t)PANORAMA_POINTS - 1;
  if ((uint8_t)c == s_cursor)
    return true;

  int64_t f = point_freq_i((uint8_t)c);
  if (f < 0 || f > (int64_t)PANORAMA_F10_MAX)
    return true;

  s_cursor = (uint8_t)c;
  /* Шаг стрелки — ровно шаг активного VFO: двигаем на одну точку окна. */
  gVfo[gActiveVfo].f10 = (uint32_t)f;
  RADIO_Apply();
  SAVE_MarkDirty();
  RADIO_VfoSetFilter(s_inactive, RADIO_ScanFilter(s_inactive, s_center));
  UI_RequestRedraw();
  return true;
}

void PANORAMA_Update(void) {
  if (!s_on)
    return;

  /* Активный VFO ушёл в КВ — RX1 снова гетеродин, обзор невозможен. */
  if (RADIO_HfActive()) {
    PANORAMA_Stop();
    return;
  }

  uint32_t center = gVfo[gActiveVfo].f10;
  uint32_t step = RADIO_StepF10();
  if (step == 0u)
    step = 1250u;

  bool reset = (step != s_step);
  if (s_arrow) {
    /* Спектр стоит: сброс только если активную частоту увели не стрелкой
     * (ввод частоты) или сменили шаг. */
    int64_t want = point_freq_i(s_cursor);
    if (want < 0 || want > (int64_t)PANORAMA_F10_MAX ||
        (uint32_t)want != center)
      reset = true;
  } else {
    /* Обычный режим: спектр ходит за активным VFO. */
    if (center != s_center)
      reset = true;
  }
  if (reset)
    panorama_recenter(center, step);

  int64_t f = point_freq_i(s_idx);
  uint16_t rssi = 0;
  if (f >= 0 && f <= (int64_t)PANORAMA_F10_MAX) {
    panorama_tune(s_inactive, (uint32_t)f);
    __udelay(PANORAMA_SETTLE_US);
    RADIO_VfoMeasure(s_inactive, &rssi, NULL, NULL);
  }
  s_pts[s_idx] = rssi;

  if (++s_idx >= PANORAMA_POINTS) {
    s_idx = 0;
    UI_RequestRedraw();
  }
}

uint16_t PANORAMA_Point(uint8_t i) {
  return i < PANORAMA_POINTS ? s_pts[i] : 0;
}

uint32_t PANORAMA_HalfSpan(void) { return s_on ? PANORAMA_CENTER * s_step : 0; }
