#include "hfscan.h"

#include "../driver/bk4819.h"
#include "../driver/debug.h"
#include "../driver/st7565.h"
#include "../driver/systick.h"
#include "../ui/graphics.h"
#include "delay.h"
#include "misc.h"
#include "radio.h"

/* Непрерывный проход по вещательным КВ-полосам через апконвертер
 * (RX0 — ПЧ 21.4 МГц, RX1 — гетеродин в TX). Каждый шаг — только
 * перестройка RX1 (RADIO_HfScanTune), RX0/ПЧ и демодулятор AM остаются
 * как выставил RADIO_Apply(). С RX0 читаются RSSI и SNR (REG_0x61).
 *
 * Станции ищутся по SNR (запас над минимумом сегмента + абсолютный мин.),
 * плюс запасные признаки: чистый noise/glitch и RSSI над локальным шумом —
 * на КВ сигнал бывает слышен, когда SNR-регистр уже шумит. Кандидат
 * подтверждается вторым замером. Сетка 2.5 кГц, чтобы попасть в пик между
 * 5-кГц каналами; отметки привязываются к 5-кГц сетке.
 * На экране — только найденные станции палками по SNR 0..30, шкала и
 * стрелка; где станции нет, уровень 0.
 * После прохода LEFT/RIGHT переключают по списку (перестройка только RX1,
 * поэтому мгновенно); PTT/MENU оставляют выбранную частоту в VFO.
 *
 * Границы — вещательные «метровые» полосы в пределах КВ-тракта (<18 МГц):
 * выше 18 МГц апконвертер уже не работает (там прямой приём, другой путь). */

#define HF_STEP_F10 250u /* 2.5 кГц: ловим пик между 5-кГц каналами */
#define HF_SETTLE_MS_DEFAULT 8u
#define HF_SETTLE_MS_MIN 2u
#define HF_SETTLE_MS_MAX 40u
#define HF_START_MS 20u
#define HF_CONFIRM_MS 8u
#define HF_SNR_MARGIN_DEFAULT 12u /* запас SNR над шумом сегмента */
#define HF_SNR_MIN_DEFAULT 76u    /* абсолютный минимум SNR */
#define HF_NOISE_MAX 48u          /* чистый канал: шум BK не выше */
#define HF_GLITCH_MAX 25u         /* и glitch не выше */
#define HF_MARK_MAX 128u
#define HF_WARM 1u
#define HF_BUCKETS 16u
#define HF_MERGE_F10 (HF_STEP_F10 * 4u) /* 10 кГц */
#define HF_BAND_NONE 0xFFu
#define HF_FLOOR_NONE 0xFFFFFFFFu
#define HF_BW BK4819_FILTER_BW_9k
#define HF_GRAPH_H 14u
#define HF_GRAPH_BASE 44u

typedef struct {
  const char *name;
  uint32_t start; /* f10 */
  uint32_t end;   /* f10, включительно */
} HfBand;

static const HfBand HF_BANDS[] = {
    {"120m", 2300u * KHZ, 2495u * KHZ},
    {"90m", 3200u * KHZ, 3400u * KHZ},
    {"75m", 3900u * KHZ, 4000u * KHZ},
    {"60m", 4750u * KHZ, 5060u * KHZ},
    {"49m", 5900u * KHZ, 6200u * KHZ},
    {"41m", 7200u * KHZ, 7600u * KHZ},
    {"31m", 9400u * KHZ, 9900u * KHZ},
    {"25m", 11600u * KHZ, 12100u * KHZ},
    {"22m", 13570u * KHZ, 13870u * KHZ},
    {"19m", 15100u * KHZ, 15800u * KHZ},
    {"16m", 17480u * KHZ, 17900u * KHZ},
};
#define HF_BAND_COUNT ((uint8_t)ARRAY_SIZE(HF_BANDS))

typedef struct {
  uint32_t f;
  uint16_t rssi;
  uint8_t snr;
} HfMark;

static bool s_active;
static bool s_scanning;
static bool s_pending;
static bool s_dirty;

static uint8_t s_band;
static uint16_t s_pos;
static uint32_t s_f;
static uint32_t s_next;
static uint32_t s_next_draw;
static uint32_t s_pend_f;
static uint32_t s_done;
static uint32_t s_total;
static uint16_t s_pend_rssi;
static uint16_t s_rssi;
static uint8_t s_snr;
static uint8_t s_pend_snr;
static uint8_t s_noise;
static uint8_t s_glitch;
static uint8_t s_count;
static uint8_t s_sel;
static uint8_t s_snr_margin = HF_SNR_MARGIN_DEFAULT;
static uint8_t s_snr_min = HF_SNR_MIN_DEFAULT;
static uint16_t s_settle_ms = HF_SETTLE_MS_DEFAULT;

/* Порог шума — на каждый сегмент полосы: АЧХ/шум плавно меняются по
 * частоте, один минимум на всю полосу давал бы ложные срабатывания на её
 * краях. */
static uint32_t s_floor[HF_BAND_COUNT][HF_BUCKETS];
static uint8_t s_snr_floor[HF_BAND_COUNT][HF_BUCKETS];
static uint8_t s_warm[HF_BAND_COUNT][HF_BUCKETS];

static HfMark s_marks[HF_MARK_MAX];
static Vfo s_saved[2];
static uint8_t s_saved_active;

static uint32_t band_channels(uint8_t i) {
  const HfBand *b = &HF_BANDS[i];
  return (b->end - b->start) / HF_STEP_F10 + 1u;
}

static uint8_t band_index_for(uint32_t f) {
  for (uint8_t i = 0; i < HF_BAND_COUNT; i++) {
    if (f >= HF_BANDS[i].start && f <= HF_BANDS[i].end)
      return i;
  }
  return HF_BAND_NONE;
}

static void read_rx(void) {
  uint16_t rssi = 0;
  uint8_t noise = 0;
  uint8_t glitch = 0;
  RADIO_VfoMeasure(0, &rssi, &noise, &glitch);
  s_rssi = rssi;
  s_noise = noise;
  s_glitch = glitch;
  /* RADIO_VfoMeasure оставил выбранным RX0; SNR — регистр 0x61 BK4819. */
  s_snr = BK4819_GetSNR();
}

static uint8_t band_buckets(uint8_t band) {
  uint32_t n = band_channels(band);
  uint32_t b = n / 16u; /* ~16 каналов на сегмент */
  if (b < 1u)
    b = 1u;
  if (b > HF_BUCKETS)
    b = HF_BUCKETS;
  return (uint8_t)b;
}

static uint8_t channel_bucket(uint8_t band, uint16_t pos) {
  uint32_t n = band_channels(band);
  uint32_t nb = band_buckets(band);
  uint32_t b = n ? ((uint32_t)pos * nb) / n : 0u;
  return (uint8_t)(b >= nb ? nb - 1u : b);
}

static void enter_channel(uint8_t band, uint16_t pos) {
  s_band = band;
  s_pos = pos;
  s_f = HF_BANDS[band].start + (uint32_t)pos * HF_STEP_F10;
  RADIO_HfScanTune(s_f);
  s_next = systick_ms() + s_settle_ms;
}

static uint32_t snap5(uint32_t f) {
  const uint32_t r = HF_STEP_F10 * 2u; /* сетка 5 кГц */
  return ((f + r / 2u) / r) * r;
}

/* Станция принимается либо по SNR над шумом сегмента, либо по «чистому»
 * каналу (низкие noise/glitch): слабая по SNR несущая с чистым демодом
 * всё равно слышна. */
static bool signal_ok(uint8_t snr, uint8_t noise, uint8_t glitch,
                      uint8_t snr_floor, uint8_t margin) {
  if (snr < s_snr_min)
    return false;
  if (snr >= (uint16_t)snr_floor + margin)
    return true;
  /* Запасной путь только для реально чистого демодулятора: иначе
   * сканер набивает список неслышимыми «станциями». */
  return noise <= HF_NOISE_MAX && glitch <= HF_GLITCH_MAX;
}

static void add_mark(uint32_t f, uint16_t rssi, uint8_t snr) {
  if (s_count) {
    HfMark *m = &s_marks[s_count - 1u];
    /* Одна станция занимает несколько шагов сетки: сливаем соседние
     * попадания в одну отметку и оставляем точку с лучшим SNR. */
    if (f >= m->f && (f - m->f) <= HF_MERGE_F10) {
      if (snr > m->snr) {
        m->f = f;
        m->rssi = rssi;
        m->snr = snr;
      }
      return;
    }
  }
  if (s_count >= HF_MARK_MAX)
    return;
  s_marks[s_count].f = f;
  s_marks[s_count].rssi = rssi;
  s_marks[s_count].snr = snr;
  s_count++;
}

static void begin_pass(void) {
  s_count = 0;
  s_sel = 0;
  s_pending = false;
  s_scanning = true;
  s_done = 0;
  uint32_t total = 0;
  for (uint8_t b = 0; b < HF_BAND_COUNT; b++) {
    total += band_channels(b);
    for (uint8_t k = 0; k < HF_BUCKETS; k++) {
      s_floor[b][k] = HF_FLOOR_NONE;
      s_snr_floor[b][k] = 0xFFu;
      s_warm[b][k] = HF_WARM;
    }
  }
  s_total = total;
  s_rssi = 0;
  s_snr = 0;
  s_noise = 0;
  s_glitch = 0;
  enter_channel(0, 0);
  s_next = systick_ms() + HF_START_MS;
  s_next_draw = systick_ms();
  s_dirty = true;
}

static void finish_scan(void) {
  s_scanning = false;
  s_pending = false;
  s_done = s_total;
  if (s_count) {
    s_sel = 0;
    s_f = s_marks[0].f;
    RADIO_HfScanTune(s_f);
    RADIO_HfSetAudio(true);
  } else {
    RADIO_HfSetAudio(false);
  }
  s_next_draw = systick_ms() + 500u;
  s_dirty = true;
}

static void advance(void) {
  s_done++;
  uint8_t b = s_band;
  uint16_t p = (uint16_t)(s_pos + 1u);
  if (p >= band_channels(b)) {
    b++;
    p = 0;
    if (b >= HF_BAND_COUNT) {
      finish_scan();
      return;
    }
  }
  enter_channel(b, p);
}

void HFSCAN_Update(void) {
  if (!s_active)
    return;

  uint32_t now = systick_ms();

  /* В режиме выбора станции раз в 500 мс освежаем RSSI/шум на экране. */
  if (!s_scanning) {
    if ((int32_t)(now - s_next_draw) >= 0) {
      s_next_draw = now + 500u;
      read_rx();
      s_dirty = true;
    }
    return;
  }

  /* Экран обновляем не чаще ~10 раз в секунду: перестройка идёт каждые
   * несколько мс, а SPI дисплея на такой темп не рассчитан. */
  if ((int32_t)(now - s_next_draw) >= 0) {
    s_next_draw = now + 100u;
    s_dirty = true;
  }
  if ((int32_t)(now - s_next) < 0)
    return;

  uint8_t bkt = channel_bucket(s_band, s_pos);
  uint32_t *fr = &s_floor[s_band][bkt];
  uint8_t *fs = &s_snr_floor[s_band][bkt];
  uint8_t *warm = &s_warm[s_band][bkt];

  if (s_pending) {
    read_rx();
    if (signal_ok(s_snr, s_noise, s_glitch, *fs, s_snr_margin)) {
      add_mark(snap5(s_pend_f), s_pend_rssi > s_rssi ? s_pend_rssi : s_rssi,
               s_pend_snr > s_snr ? s_pend_snr : s_snr);
      s_dirty = true;
    } else {
      if (s_rssi < *fr)
        *fr = s_rssi;
      if (s_snr < *fs)
        *fs = s_snr;
    }
    s_pending = false;
    advance();
    return;
  }

  read_rx();

  if (*warm) {
    (*warm)--;
    if (s_rssi < *fr)
      *fr = s_rssi;
    if (s_snr < *fs)
      *fs = s_snr;
    advance();
    return;
  }

  if (*fs == 0xFFu)
    *fs = s_snr;
  if (*fr == HF_FLOOR_NONE)
    *fr = s_rssi;

  if (signal_ok(s_snr, s_noise, s_glitch, *fs, s_snr_margin)) {
    s_pending = true;
    s_pend_f = s_f;
    s_pend_rssi = s_rssi;
    s_pend_snr = s_snr;
    s_next = now + HF_CONFIRM_MS;
    return;
  }

  if (s_rssi < *fr)
    *fr = s_rssi;
  if (s_snr < *fs)
    *fs = s_snr;
  advance();
}

bool HFSCAN_Start(void) {
  if (s_active)
    return true;

  s_saved[0] = gVfo[0];
  s_saved[1] = gVfo[1];
  s_saved_active = gActiveVfo;

  Vfo *v = &gVfo[gActiveVfo];
  v->f10 = HF_BANDS[0].start;
  v->mod = RADIO_MOD_AM;
  v->bw = HF_BW;
  v->step = 5u; /* 5 кГц */
  v->gain = AUTO_GAIN_INDEX;
  v->sql_open = false;
  RADIO_Apply();

  if (!RADIO_HfActive()) {
    gVfo[0] = s_saved[0];
    gVfo[1] = s_saved[1];
    gActiveVfo = s_saved_active;
    RADIO_Apply();
    return false;
  }

  /* RADIO_Apply не должен оставить звук открытым (SIDE-монитор и т.п.):
   * на время прохода тракт глушим принудительно. AFC на RX0 обязательно
   * выключаем: SetModulation(AM) её разрешает, и она уводит ПЧ от 21.4 МГц
   * на предыдущую станцию, портя замеры при перестройке. */
  BK4819_SelectReceiver(0);
  BK4819_SetAFC(0);
  RADIO_HfSetAudio(false);
  s_active = true;
  begin_pass();
  return true;
}

void HFSCAN_Stop(void) {
  if (!s_active)
    return;
  s_active = false;
  s_scanning = false;
  s_pending = false;
  s_dirty = false;

  RADIO_HfSetAudio(false);
  /* Дать аудиоусилителю и AF DAC окончательно замолчать, прежде чем
   * возвращать RX1 из TX (LO) в приём: иначе на выходе слышен щелчок. */
  delay_ms(HF_SETTLE_MS_DEFAULT);
  gVfo[0] = s_saved[0];
  gVfo[1] = s_saved[1];
  gActiveVfo = s_saved_active;
  RADIO_Apply();
}

void HFSCAN_Capture(void) {
  if (!s_active)
    return;

  uint32_t f = s_scanning ? s_f : (s_count ? s_marks[s_sel].f : s_f);
  s_active = false;
  s_scanning = false;
  s_pending = false;
  s_dirty = false;

  RADIO_HfSetAudio(false);
  delay_ms(HF_SETTLE_MS_DEFAULT);
  gVfo[0] = s_saved[0];
  gVfo[1] = s_saved[1];
  gActiveVfo = s_saved_active;
  gVfo[s_saved_active].sql_open = true;
  if (!RADIO_TuneTo(f))
    RADIO_Apply();
}

static void station_step(int8_t dir) {
  if (s_scanning || !s_count)
    return;
  if (dir > 0)
    s_sel = (uint8_t)((s_sel + 1u) % s_count);
  else
    s_sel = (uint8_t)((s_sel + s_count - 1u) % s_count);
  s_f = s_marks[s_sel].f;
  RADIO_HfScanTune(s_f);
  RADIO_HfSetAudio(true);
  s_dirty = true;
}

void HFSCAN_HandleKey(KEY_Code_t key, KEY_State_t event) {
  if (!s_active)
    return;

  if (event == KEY_EVENT_HOLD && key == KEY_1) {
    RADIO_HfSetAudio(false);
    begin_pass();
    return;
  }
  if (event == KEY_EVENT_HOLD && key == KEY_5) {
    if (s_scanning)
      finish_scan();
    return;
  }

  if (s_scanning) {
    if (event != KEY_EVENT_RELEASE)
      return;
    if (key == KEY_MENU || key == KEY_PTT || key == KEY_PTT2)
      HFSCAN_Capture();
    else if (key == KEY_EXIT)
      HFSCAN_Stop();
    return;
  }

  /* Пока идёт выбор станции, стрелки листают найденное (с автоповтором). */
  if ((event == KEY_EVENT_PRESS || event == KEY_EVENT_REPEAT) &&
      (key == KEY_LEFT || key == KEY_RIGHT)) {
    station_step(key == KEY_RIGHT ? +1 : -1);
    return;
  }
  if (event != KEY_EVENT_RELEASE)
    return;

  switch (key) {
  case KEY_MENU:
  case KEY_PTT:
  case KEY_PTT2:
    HFSCAN_Capture();
    break;
  case KEY_EXIT:
    HFSCAN_Stop();
    break;
  default:
    break;
  }
}

bool HFSCAN_IsActive(void) { return s_active; }

bool HFSCAN_TakeDirty(void) {
  bool d = s_dirty;
  s_dirty = false;
  return d;
}

static uint8_t band_x(uint32_t f, const HfBand *b) {
  uint32_t span = b->end - b->start;
  if (!span)
    return 0;
  if (f < b->start)
    f = b->start;
  if (f > b->end)
    f = b->end;
  uint32_t x = (f - b->start) * (LCD_WIDTH - 1u) / span;
  return (uint8_t)(x > LCD_WIDTH - 1u ? LCD_WIDTH - 1u : x);
}

/* SNR BK (REG_0x61) → 0..30, как в s0v4: raw 24..170 → 0..30. */
static uint8_t snr_units(uint8_t raw) {
  if (raw <= 24u)
    return 0;
  if (raw >= 170u)
    return 30u;
  return (uint8_t)(((uint16_t)(raw - 24u) * 30u) / 146u);
}

static uint8_t snr_bar_h(uint8_t raw) {
  return (uint8_t)((uint16_t)snr_units(raw) * HF_GRAPH_H / 30u);
}

void HFSCAN_Render(void) {
  UI_ClearStatus();
  UI_ClearScreen();

  uint8_t bi = band_index_for(s_f);
  if (bi == HF_BAND_NONE)
    bi = s_band < HF_BAND_COUNT ? s_band : 0u;
  const HfBand *b = &HF_BANDS[bi];

  PrintSmallEx(0, 6, POS_L, C_FILL, "HF SCAN");
  if (s_scanning) {
    uint32_t pct = s_total ? (s_done * 100u) / s_total : 0u;
    PrintSmallEx(LCD_WIDTH - 1, 6, POS_R, C_FILL, "%u%%", (unsigned)pct);
  } else {
    PrintSmallEx(LCD_WIDTH - 1, 6, POS_R, C_FILL, "DONE");
  }
  DrawHLine(0, 8, LCD_WIDTH, C_FILL);

  PrintSmallEx(0, 14, POS_L, C_FILL, "BAND %s", b->name);
  if (!s_scanning && s_count)
    PrintSmallEx(LCD_WIDTH - 1, 14, POS_R, C_FILL, "%u/%u S%u", s_sel + 1u,
                 s_count, s_snr);
  else
    PrintSmallEx(LCD_WIDTH - 1, 14, POS_R, C_FILL, "FOUND %u", s_count);

  PrintBiggestDigitsEx(LCD_WIDTH - 1, 29, POS_R, C_FILL, "%u.%05u", s_f / MHZ,
                       s_f % MHZ);

  /* Палки только для найденных станций: где станции нет — SNR 0 (пусто).
   * Высота — SNR 0..30, как в s0v4 (raw 24..170 -> 0..30). */
  const uint8_t base = HF_GRAPH_BASE;
  uint32_t span = b->end - b->start;
  for (uint8_t i = 0; i < s_count; i++) {
    const HfMark *m = &s_marks[i];
    if (m->f < b->start || m->f > b->end)
      continue;
    uint8_t h = snr_bar_h(m->snr);
    if (!h)
      continue;
    uint8_t x = band_x(m->f, b);
    if (!s_scanning && i == s_sel)
      FillRect(x - 1, (int16_t)(base - h), 3, h, C_FILL);
    else
      DrawVLine(x, (int16_t)(base - h), h, C_FILL);
  }
  DrawHLine(0, base, LCD_WIDTH, C_FILL);

  /* Деления шкалы: 25/50/100 кГц в зависимости от полосы. */
  uint32_t tick = 100u * KHZ;
  if (span < 150u * KHZ)
    tick = 25u * KHZ;
  else if (span < 400u * KHZ)
    tick = 50u * KHZ;
  for (uint32_t tf = b->start + tick; tf < b->end; tf += tick)
    DrawVLine(band_x(tf, b), base + 1, 1, C_FILL);

  /* Стрелка под шкалой на текущей/выбранной частоте. */
  uint8_t cx = band_x(s_f, b);
  DrawVLine(cx, base + 1, 1, C_FILL);
  FillRect(cx - 1, base + 2, 3, 1, C_FILL);
  FillRect(cx - 2, base + 3, 5, 1, C_FILL);

  /* Метка верхней границы шкалы SNR. */
  PrintSmallEx(0, base - HF_GRAPH_H + 1, POS_L, C_INVERT, "30");

  if (!s_scanning && !s_count)
    PrintSmallEx(0, 52, POS_L, C_FILL, "NO STATIONS");
  else
    PrintSmallEx(0, 52, POS_L, C_FILL, "r%u s%u n%u g%u", s_rssi, s_snr,
                 s_noise, s_glitch);
  if (s_scanning)
    PrintSmallEx(0, 57, POS_L, C_FILL, "SCAN %u/%u", (unsigned)s_done,
                 (unsigned)s_total);
  else
    PrintSmallEx(0, 57, POS_L, C_FILL, "1=RESCAN L/R=STN");
  PrintSmallEx(0, 63, POS_L, C_FILL, "PTT=GO EXIT=BACK");

  ST7565_Blit();
}

void HFSCAN_PrintState(void) {
  debug_print("[hf] ");
  if (!s_active) {
    debug_println("off");
    return;
  }
  debug_print(s_scanning ? "SCAN " : "HOLD ");
  debug_f10(s_f);
  uint8_t sb = band_index_for(s_f);
  uint16_t pos;
  if (sb == HF_BAND_NONE) {
    sb = s_band < HF_BAND_COUNT ? s_band : 0u;
    pos = s_pos;
  } else {
    pos = (uint16_t)((s_f - HF_BANDS[sb].start) / HF_STEP_F10);
  }
  uint8_t bkt = channel_bucket(sb, pos);
  uint32_t floor = s_floor[sb][bkt];
  uint8_t sfloor = s_snr_floor[sb][bkt];
  debug_print(" band=");
  debug_print(HF_BANDS[sb].name);
  debug_print(" r=");
  debug_u32(s_rssi);
  debug_print(" snr=");
  debug_u32(s_snr);
  debug_print(" floor=");
  debug_u32(floor == HF_FLOOR_NONE ? 0u : floor);
  debug_print(" sfloor=");
  debug_u32(sfloor == 0xFFu ? 0u : sfloor);
  debug_print(" sm=");
  debug_u32(s_snr_margin);
  debug_print(" smin=");
  debug_u32(s_snr_min);
  debug_print(" settle=");
  debug_u32(s_settle_ms);
  debug_print(" marks=");
  debug_u32(s_count);
  debug_print(" sel=");
  debug_u32(s_sel);
  debug_println("");
}

void HFSCAN_PrintMarks(void) {
  debug_print("[hfl] n=");
  debug_u32(s_count);
  debug_print(" sel=");
  debug_u32(s_sel);
  debug_println("");
  for (uint8_t i = 0; i < s_count; i++) {
    debug_print(i == s_sel ? " * " : "   ");
    debug_f10(s_marks[i].f);
    debug_print(" r=");
    debug_u32(s_marks[i].rssi);
    debug_print(" s=");
    debug_u32(s_marks[i].snr);
    debug_println("");
  }
}

void HFSCAN_Probe(uint32_t f10) {
  if (!s_active && !RADIO_HfActive()) {
    debug_println("[hfp] no hf");
    return;
  }
  RADIO_HfScanTune(f10);
  __udelay(s_settle_ms * 1000u);
  uint16_t rssi = 0;
  uint8_t noise = 0;
  uint8_t glitch = 0;
  RADIO_VfoMeasure(0, &rssi, &noise, &glitch);
  uint8_t snr = BK4819_GetSNR();
  debug_print("[hfp] ");
  debug_f10(f10);
  debug_print(" r=");
  debug_u32(rssi);
  debug_print(" n=");
  debug_u32(noise);
  debug_print(" g=");
  debug_u32(glitch);
  debug_print(" snr=");
  debug_u32(snr);
  debug_println("");
}

void HFSCAN_SetSnrMargin(uint8_t margin) { s_snr_margin = margin; }
uint8_t HFSCAN_SnrMargin(void) { return s_snr_margin; }
void HFSCAN_SetSnrMin(uint8_t value) { s_snr_min = value; }
uint8_t HFSCAN_SnrMin(void) { return s_snr_min; }
void HFSCAN_SetSettle(uint16_t ms) {
  if (ms < HF_SETTLE_MS_MIN)
    ms = HF_SETTLE_MS_MIN;
  if (ms > HF_SETTLE_MS_MAX)
    ms = HF_SETTLE_MS_MAX;
  s_settle_ms = ms;
}
uint16_t HFSCAN_Settle(void) { return s_settle_ms; }
