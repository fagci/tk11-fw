#include "analyser.h"

#include "../driver/bk4819.h"
#include "../driver/st7565.h"
#include "../driver/systick.h"
#include "../helper/analysermenu.h"
#include "../helper/measurements.h"
#include "../ui/graphics.h"
#include "../ui/spectrum.h"
#include "../ui/toast.h"
#include "delay.h"
#include "loot.h"
#include "misc.h"
#include "radio.h"

/* ── Константы ───────────────────────────────────────────────────────────── */

#define ANALYSER_F10_MAX (1300u * MHZ)
#define DEFAULT_RANGE_START 43307500u
#define CUR_INFO_TIMEOUT_MS 2000
#define DELAY_BLOCKING_MAX_US 10000
#define DELAY_DEFAULT_US 2200
#define DELAY_MAX_US 90000
#define KEY6_DOUBLE_TAP_MS 300
#define VERIFY_MS 20
#define VERIFY_NEED 3
#define CURSOR_VERIFY_MS 100
#define GATE_POLL_MS 300
#define RENDER_MIN_MS 60

/* dBm-границы шкалы */
#define DBM_MIN_LO -140
#define DBM_MIN_HI 9
#define DBM_MAX_LO -139
#define DBM_MAX_HI 10

/* Раскладка */
#define SPLIT_GAP 4
#define SPECTRUM_H_FULL 44
#define SPECTRUM_H_SPLIT 24 /* под peaks/listen/RSSI bar */

#define RANGE_STACK_DEPTH 8
#define LCD_XCENTER (LCD_WIDTH / 2)

static const uint32_t POW10[] = {1,      10,      100,     1000,
                                 10000,  100000,  1000000, 10000000};

/* ── Состояние ───────────────────────────────────────────────────────────── */

static bool s_inited;
static bool s_active;
static SpectrumRange s_range;
static SpectrumRange s_stack[RANGE_STACK_DEPTH];
static uint8_t s_stack_top;

static uint32_t s_delay = DELAY_DEFAULT_US;
static uint32_t s_scanF;
static Measurement s_msm;
static uint32_t s_cursorRangeTimeout;

/* Приёмники: 0 = A/RX0 (свип), 1 = B/RX1 (прослушивание).
 * В КВ-режиме оба индекса — 0: RX0 принимает ПЧ, RX1 гетеродин в TX. */
static uint8_t s_scan_rx;
static uint8_t s_listen_rx;
static bool s_hfMode;
static bool s_listening;   /* есть цель прослушивания (авто или курсор) */
static bool s_audioOpen;   /* AF-тракт второго приёмника реально открыт */
static uint32_t s_listenF;
static uint16_t s_listenRssi;
static bool s_resume_audio;

/* Ручной режим: курсор двигает второй приёмник, первый продолжает свип. */
static bool s_cursorListen;
static bool s_cursorVerifying;
static uint8_t s_cursorRepeats;
static uint32_t s_cursorVerifyAt;
static uint32_t s_cursorF;

/* Периодический гейт второго приёмника по noise/glitch — чтобы не слышать
 * «шр-шр» на шумовой частоте. */
static uint32_t s_gatePollAt;
static uint8_t s_gateBad;

/* Подтверждение кандидата на втором приёмнике: свип не останавливается. */
static bool s_verifying;
static uint32_t s_verifyF;
static uint32_t s_verifyAt;
static uint8_t s_verifyHits;
static bool s_verifyPrevListen;
static uint32_t s_verifyPrevF;

static Vfo s_saved[2];
static uint8_t s_saved_active;

/* Неблокирующее ожидание settle при delay > DELAY_BLOCKING_MAX_US */
static uint32_t s_scanWaitUntil;
static bool s_scanAwaitingSettle;

/* Маркеры A/B: auto = копируются с пиков, manual = зафиксированы. */
typedef struct {
  uint32_t f;
  bool manual;
} Marker;

static Marker s_markerA;
static Marker s_markerB;

/* Тюнер шумодава */
static SQL s_sq;
static bool s_showSqTuner;
static uint8_t s_lastSquelchLevel = 0xFF;

typedef enum {
  SQ_EDIT_RSSI,
  SQ_EDIT_NOISE,
  SQ_EDIT_GLITCH,
} SqEditParam;

static SqEditParam s_sqEditParam = SQ_EDIT_RSSI;

/* Отображаемый параметр спектра (KEY_0 при открытом оверлее) */
typedef enum {
  SPAR_RSSI,
  SPAR_NOISE,
  SPAR_GLITCH,
  SPAR_LNA_PEAK,
  SPAR_AGC_RSSI,
  SPAR_UPPER_PWR,
  SPAR_LOWER_PWR,
  SPAR_SNR,
  SPAR_SIG_PWR,
  SPAR_AFC,
  SPAR_COUNT,
} SpecParam;

static const char *const SPAR_NAMES[SPAR_COUNT] = {
    "RSSI", "NOISE", "GLITCH", "LNAPK", "AGCR",
    "UPWR", "LPWR",  "SNR",    "SPWR",  "AFC",
};

static SpecParam s_specParam = SPAR_RSSI;
static uint16_t s_specValue;
static uint16_t s_specLine = 64;

/* dBm-тюнер */
static bool s_showDbmTuner;
static bool s_preciseMode;
static bool s_autoLevelMode;
static uint32_t s_key6PendingSingle;

/* Режимы анализатора */
typedef enum {
  MODE_SCAN, /* спектр + прослушивание вторым приёмником */
  MODE_PEAKS,
  MODE_COUNT,
} AnalyserMode;

static AnalyserMode s_mode = MODE_SCAN;

/* Top-N пиков в режиме PEAKS */
#define PEAKS_N 3
#define PEAKS_MIN_GAP 8

typedef struct {
  uint8_t x;
  uint16_t rssi;
} PeakEntry;

static PeakEntry s_peaks[PEAKS_N];
static uint8_t s_peaksFound;

/* Ввод частоты (диапазон / маркер) */
typedef enum {
  IN_NONE,
  IN_RANGE_START,
  IN_RANGE_END,
  IN_MARKER,
} InputMode;

static InputMode s_input;
static char s_ibuf[10];
static uint8_t s_ilen;
static uint8_t s_ifrac;
static bool s_idot;
static uint32_t s_newStart;

/* Троттлинг отрисовки */
static bool s_dirty;
static uint32_t s_renderAt;

/* ── Утилиты ─────────────────────────────────────────────────────────────── */

static void mark_dirty(bool immediate) {
  s_dirty = true;
  if (immediate)
    s_renderAt = 0;
}

static int16_t clamp_i16(int16_t v, int16_t lo, int16_t hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

/* Задержка между точками. */
static uint32_t adjust_delay(int32_t inc) {
  uint32_t step;
  if (s_delay < 3000)
    step = 100;
  else if (s_delay < 10000)
    step = 1000;
  else
    step = 5000;
  int32_t nd = (int32_t)s_delay + (inc > 0 ? (int32_t)step : -(int32_t)step);
  if (nd < 0)
    return 0;
  if (nd > DELAY_MAX_US)
    return DELAY_MAX_US;
  return (uint32_t)nd;
}

static void set_delay_us(uint32_t d) {
  if (d == s_delay)
    return;
  s_delay = d;
  s_scanAwaitingSettle = false;
  mark_dirty(false);
}

/* glitch зашкаливает при precise + delay < 25 мс */
static bool glitch_disabled(void) {
  return s_preciseMode && s_delay < 25000;
}

/* ── Шумодав ─────────────────────────────────────────────────────────────── */

static void sq_apply_level(uint8_t level) {
  /* Уровень 0 в GetSql — «всегда открыт»; анализатору это не подходит:
   * тракт перестраивался бы как на сигнале в каждой точке. */
  if (level == 0)
    level = 1;
  if (level > 10)
    level = 10;
  s_sq = GetSql(level);
}

static void apply_squelch_preset(void) {
  if (s_showSqTuner)
    return;
  uint8_t level = gVfo[s_scan_rx].sql_value;
  if (level == s_lastSquelchLevel)
    return;
  s_lastSquelchLevel = level;
  sq_apply_level(level);
}

/* ── Диапазон ────────────────────────────────────────────────────────────── */

static SpectrumRange *range_peek(void) { return &s_stack[s_stack_top]; }

static void range_push(SpectrumRange r) {
  if (s_stack_top + 1u < RANGE_STACK_DEPTH)
    s_stack[++s_stack_top] = r;
  else
    s_stack[s_stack_top] = r;
}

static void range_pop(void) {
  if (s_stack_top > 0)
    s_stack_top--;
}

static bool need_split(void) { return s_mode == MODE_PEAKS || s_listening; }

static void refresh_spectrum_h(void) {
  uint8_t h = need_split() ? SPECTRUM_H_SPLIT : SPECTRUM_H_FULL;
  if (h == SPECTRUM_H)
    return;
  SPECTRUM_H = h;
  SP_Init(&s_range);
}

static void on_range_changed(void) {
  s_peaksFound = 0;
  if (!s_markerA.manual)
    s_markerA.f = 0;
  if (!s_markerB.manual)
    s_markerB.f = 0;
  s_scanAwaitingSettle = false;
}

static void cursor_center_range(void) {
  uint32_t step = RADIO_StepF10At(s_range.step);
  uint32_t mid = s_range.start / 2u + s_range.end / 2u;
  if (step)
    mid = RoundToStep(mid, step);
  if (mid < s_range.start)
    mid = s_range.start;
  if (mid >= s_range.end && s_range.end > step)
    mid = s_range.end - step;
  s_cursorF = mid;
  CUR_SetF(mid);
}

static void set_range(uint32_t fs, uint32_t fe) {
  if (fe <= fs)
    return;
  if (fe > ANALYSER_F10_MAX)
    fe = ANALYSER_F10_MAX;
  s_range.start = fs;
  s_range.end = fe;
  s_range.step = gVfo[gActiveVfo].step;
  s_scanF = fs;
  s_msm.f = fs;
  s_stack_top = 0;
  s_stack[0] = s_range;
  SP_Init(&s_range);
  CUR_Reset();
  cursor_center_range();
  on_range_changed();
  mark_dirty(true);
}

/* Центрировать обзор на частоте активного VFO (при старте с другого
 * диапазона/режима, чтобы не остался старый обзор). */
static void range_center_on_vfo(void) {
  s_range.step = gVfo[gActiveVfo].step;
  uint32_t w = RADIO_StepF10At(s_range.step);
  if (!w)
    w = 1250u;
  uint32_t center = gVfo[gActiveVfo].f10;
  if (!center)
    center = DEFAULT_RANGE_START;
  uint32_t half = (w * LCD_WIDTH) / 2u;
  uint32_t fs = center > half ? center - half : 0;
  uint32_t fe = fs + w * LCD_WIDTH;
  if (fe > ANALYSER_F10_MAX) {
    fe = ANALYSER_F10_MAX;
    fs = fe - w * LCD_WIDTH;
  }
  set_range(fs, fe);
}

static void apply_range_from_peek(void) {
  s_range = *range_peek();
  gVfo[gActiveVfo].step = s_range.step;
  s_scanF = s_range.start;
  s_msm.f = s_range.start;
  SP_Init(&s_range);
  CUR_Reset();
  cursor_center_range();
  on_range_changed();
  mark_dirty(true);
}

static bool range_valid(uint32_t fs, uint32_t fe) {
  return fs < fe && fe <= ANALYSER_F10_MAX && (fe - fs) >= 2u;
}

/* ── Пики / маркеры ──────────────────────────────────────────────────────── */

static void update_peaks(void) {
  s_peaksFound = 0;
  bool used[LCD_WIDTH] = {0};

  for (uint8_t p = 0; p < PEAKS_N; p++) {
    uint16_t best = 0;
    uint8_t bestX = 0xFF;
    for (uint8_t x = 0; x < LCD_WIDTH; x++) {
      if (used[x])
        continue;
      uint16_t r = SP_GetPointRSSI(x);
      if (r > best) {
        best = r;
        bestX = x;
      }
    }
    if (bestX == 0xFF || best == 0)
      break;

    s_peaks[p].x = bestX;
    s_peaks[p].rssi = best;
    s_peaksFound++;

    uint8_t lo = bestX > PEAKS_MIN_GAP ? bestX - PEAKS_MIN_GAP : 0;
    uint8_t hi = bestX + PEAKS_MIN_GAP < LCD_WIDTH ? bestX + PEAKS_MIN_GAP
                                                   : LCD_WIDTH - 1;
    for (uint8_t x = lo; x <= hi; x++)
      used[x] = true;
  }
}

static void update_markers_from_peaks(void) {
  if (!s_markerA.manual)
    s_markerA.f = (s_peaksFound > 0) ? SP_X2F(s_peaks[0].x) : 0;
  if (!s_markerB.manual)
    s_markerB.f = (s_peaksFound > 1) ? SP_X2F(s_peaks[1].x) : 0;
}

static void cycle_mode(void) {
  s_mode = (AnalyserMode)((s_mode + 1) % MODE_COUNT);
  s_peaksFound = 0;
  if (!s_markerA.manual)
    s_markerA.f = 0;
  if (!s_markerB.manual)
    s_markerB.f = 0;
  refresh_spectrum_h();
  mark_dirty(true);
  TOAST_Push(s_mode == MODE_PEAKS ? "PEAKS" : "SCAN");
}

/* ── Параметр спектра ────────────────────────────────────────────────────── */

static uint16_t read_spec_param(void) {
  switch (s_specParam) {
  case SPAR_NOISE:
    return BK4819_GetNoise();
  case SPAR_GLITCH:
    return BK4819_GetGlitch();
  case SPAR_LNA_PEAK:
    return BK4819_GetLnaPeakRSSI();
  case SPAR_AGC_RSSI:
    return BK4819_GetAgcRSSI();
  case SPAR_UPPER_PWR:
    return BK4819_GetUpperChannelRelativePower();
  case SPAR_LOWER_PWR:
    return BK4819_GetLowerChannelRelativePower();
  case SPAR_SNR:
    return BK4819_GetSNR();
  case SPAR_SIG_PWR:
    return BK4819_GetSignalPower();
  case SPAR_AFC: {
    int16_t afc = BK4819_GetAFCValue();
    uint16_t mag = (uint16_t)(afc < 0 ? -afc : afc);
    return mag > 1023 ? 1023 : mag;
  }
  default:
    return s_msm.rssi;
  }
}

static VMinMax spec_param_scale(void) {
  switch (s_specParam) {
  case SPAR_NOISE:
    return (VMinMax){.vMin = 0, .vMax = 128};
  case SPAR_AFC:
    return (VMinMax){.vMin = 0, .vMax = 1024};
  case SPAR_SIG_PWR:
    return (VMinMax){.vMin = 0, .vMax = 64};
  default:
    return (VMinMax){.vMin = 0, .vMax = 256};
  }
}

static void apply_auto_span_for_param(void) {
  if (s_specParam == SPAR_RSSI) {
    SP_SetAutoLevelMinSpan(40);
    return;
  }
  VMinMax sc = spec_param_scale();
  uint16_t span = (sc.vMax - sc.vMin) / 10;
  SP_SetAutoLevelMinSpan(span ? span : 2);
}

static void cycle_spec_param(void) {
  s_specParam = (SpecParam)((s_specParam + 1) % SPAR_COUNT);
  apply_auto_span_for_param();
  SP_Init(&s_range);
  TOAST_Push("%s", SPAR_NAMES[s_specParam]);
  mark_dirty(true);
}

/* ── dBm-границы ─────────────────────────────────────────────────────────── */

static void apply_dbm_bounds(int16_t newMin, int16_t newMax, bool maxChanged) {
  newMin = clamp_i16(newMin, DBM_MIN_LO, DBM_MIN_HI);
  newMax = clamp_i16(newMax, DBM_MAX_LO, DBM_MAX_HI);
  if (newMax <= newMin) {
    if (maxChanged)
      newMin = newMax - 1;
    else
      newMax = newMin + 1;
  }
  ANALYSERMENU_SetDbmMin(newMin);
  ANALYSERMENU_SetDbmMax(newMax);
  mark_dirty(true);
}

/* ── Приёмники ───────────────────────────────────────────────────────────── */

static void tune_listener(uint32_t f) {
  if (s_hfMode)
    RADIO_HfTune(f);
  else
    RADIO_VfoTune(s_listen_rx, f);
}

static void audio_hw_off(void) {
  if (s_hfMode) {
    RADIO_HfSetAudio(false);
    s_audioOpen = false;
    return;
  }
  RADIO_VfoSetAudio(s_listen_rx, false);
  BK4819_SelectReceiver(s_listen_rx);
  BK4819_ToggleAFDAC(false);
  s_audioOpen = false;
}

static void audio_on(void) {
  if (s_audioOpen)
    return;
  if (s_hfMode) {
    RADIO_HfSetAudio(true);
    s_audioOpen = true;
    return;
  }
  RADIO_VfoSetAudio(s_listen_rx, true);
  s_audioOpen = true;
}

/* Гасим AF свипующего тракта на время перестройки. В КВ это RX0/ПЧ. */
static void scan_audio_off(void) {
  if (s_hfMode) {
    RADIO_HfSetAudio(false);
    return;
  }
  BK4819_SelectReceiver(s_scan_rx);
  BK4819_SetAF(BK4819_AF_MUTE);
  BK4819_ToggleAFDAC(false);
}

static void listen_at(uint32_t f) {
  if (f == 0 || f > ANALYSER_F10_MAX)
    return;
  s_verifying = false;
  s_cursorVerifying = false;

  bool was = s_listening;
  s_listenF = f;
  s_listening = true;
  audio_hw_off();
  tune_listener(f);
  s_listenRssi = 0;
  s_gateBad = 0;
  s_gatePollAt = systick_ms() + CURSOR_VERIFY_MS;
  LOOT_Hit(f, s_msm.rssi, RADIO_MOD_FM, BK4819_FILTER_BW_12k);
  if (!was)
    refresh_spectrum_h();
  mark_dirty(true);
}

/* Начать подтверждение кандидата вторым приёмником. Audio на время проверки
 * глушим; свипующий тракт продолжает перебор. */
static void start_verify(uint32_t f) {
  s_verifyPrevListen = s_listening;
  s_verifyPrevF = s_listenF;
  audio_hw_off();
  tune_listener(f);
  s_verifyF = f;
  s_verifyHits = 0;
  s_verifyAt = systick_ms() + VERIFY_MS;
  s_verifying = true;
}

static void verify_tick(void) {
  if (!s_verifying)
    return;
  uint32_t now = systick_ms();
  if ((int32_t)(now - s_verifyAt) < 0)
    return;

  uint16_t rssi = 0;
  uint8_t noise = 0, glitch = 0;
  RADIO_VfoMeasure(s_listen_rx, &rssi, &noise, &glitch);
  bool ok = (noise <= s_sq.no) && (glitch_disabled() || glitch <= s_sq.go);

  if (ok && ++s_verifyHits >= VERIFY_NEED) {
    s_verifying = false;
    s_listenF = s_verifyF;
    s_listenRssi = rssi;
    s_gateBad = 0;
    s_gatePollAt = now + GATE_POLL_MS;
    if (!s_listening) {
      s_listening = true;
      refresh_spectrum_h();
    }
    audio_on();
    LOOT_Hit(s_listenF, rssi, RADIO_MOD_FM, BK4819_FILTER_BW_12k);
    mark_dirty(true);
    return;
  }
  if (!ok) {
    s_verifying = false;
    if (s_verifyPrevListen) {
      tune_listener(s_verifyPrevF);
      s_gateBad = 0;
      s_gatePollAt = now + CURSOR_VERIFY_MS;
    }
    mark_dirty(true);
    return;
  }
  s_verifyAt = now + VERIFY_MS;
}

static bool listener_sample(uint16_t *rssi) {
  uint16_t r = 0;
  uint8_t noise = 0, glitch = 0;
  RADIO_VfoMeasure(s_listen_rx, &r, &noise, &glitch);
  if (rssi)
    *rssi = r;
  return (noise <= s_sq.no) && (glitch_disabled() || glitch <= s_sq.go);
}

/* Периодический гейт второго приёмника по noise/glitch. */
static void listener_gate(void) {
  if (s_verifying)
    return;
  if (!s_listening && !s_cursorListen)
    return;

  uint32_t now = systick_ms();

  /* Ручной курсор — это monitor: шумодав второго тракта всегда открыт.
   * Ждём только короткую паузу после перестройки, чтобы не слышать
   * переходный «ш-ш» при движении стрелки. */
  if (s_cursorListen) {
    if (s_cursorVerifying) {
      if ((int32_t)(now - s_cursorVerifyAt) < 0)
        return;
      s_cursorVerifying = false;
    }
    if (!s_audioOpen) {
      s_gateBad = 0;
      audio_on();
      mark_dirty(false);
    }
    if ((int32_t)(now - s_gatePollAt) >= 0) {
      s_gatePollAt = now + GATE_POLL_MS;
      s_listenRssi = RADIO_VfoRssi(s_listen_rx);
      mark_dirty(false);
    }
    return;
  }

  /* КВ: второго тракта нет, поэтому удержанную точку просто слушаем. */
  if (s_hfMode) {
    if ((int32_t)(now - s_gatePollAt) >= 0) {
      s_gatePollAt = now + GATE_POLL_MS;
      if (!s_audioOpen)
        audio_on();
      s_listenRssi = RADIO_VfoRssi(s_listen_rx);
      mark_dirty(false);
    }
    return;
  }

  /* Авто-режим: звук держим только на подтверждённой чистой частоте. */
  if ((int32_t)(now - s_gatePollAt) < 0)
    return;
  s_gatePollAt = now + GATE_POLL_MS;

  uint16_t rssi = 0;
  bool ok = listener_sample(&rssi);
  s_listenRssi = rssi;

  if (ok) {
    s_gateBad = 0;
    audio_on();
  } else {
    if (s_gateBad < 3)
      s_gateBad++;
    if (s_gateBad >= 2)
      audio_hw_off();
  }
  mark_dirty(false);
}

static void cursor_listen_tune(void) {
  if (!s_cursorListen)
    return;

  if (s_cursorF < s_range.start || s_cursorF >= s_range.end)
    cursor_center_range();
  uint32_t f = s_cursorF;
  if (f > ANALYSER_F10_MAX)
    return;

  bool was = s_listening;
  s_cursorF = f;
  s_listenF = f;
  s_listening = true;
  audio_hw_off();
  tune_listener(f);
  s_verifying = false;
  s_cursorVerifying = true;
  s_cursorVerifyAt = systick_ms() + CURSOR_VERIFY_MS;
  s_gateBad = 0;
  s_listenRssi = 0;
  if (!was)
    refresh_spectrum_h();
  mark_dirty(true);
}

static void toggle_cursor_listen(void) {
  s_cursorListen = !s_cursorListen;
  s_verifying = false;
  s_cursorVerifying = false;

  if (s_cursorListen) {
    cursor_listen_tune();
    TOAST_Push("CURSOR LISTEN");
  } else {
    audio_hw_off();
    s_listening = false;
    s_cursorF = 0;
    s_gateBad = 0;
    refresh_spectrum_h();
    TOAST_Push("AUTO LISTEN");
  }
  mark_dirty(true);
}

static void stop_listening(void) {
  s_verifying = false;
  s_cursorVerifying = false;
  s_cursorListen = false;
  s_cursorF = 0;
  audio_hw_off();
  if (!s_listening)
    return;
  s_listening = false;
  refresh_spectrum_h();
  mark_dirty(true);
}

static void lock_to_peak(void) {
  uint32_t f = SP_GetPeakF();
  if (!f)
    return;
  s_cursorListen = false;
  s_cursorVerifying = false;
  s_scanF = f;
  s_msm.f = f;
  listen_at(f);
}

/* ── Измерение / свип ────────────────────────────────────────────────────── */

static void measure(void) {
  BK4819_SelectReceiver(s_scan_rx);
  s_msm.f = s_scanF;
  s_msm.rssi = BK4819_GetRSSI();
  s_msm.noise = BK4819_GetNoise();
  s_msm.glitch = glitch_disabled() ? 0 : BK4819_GetGlitch();

  /* Кандидат определяем только по RSSI: noise/glitch сразу после
   * перестройки ещё не устоялись. Их проверяет второй приёмник (verify_tick)
   * уже на выбранной частоте, пока свип продолжается. */
  s_msm.open = (s_msm.rssi >= s_sq.ro);

  s_specValue = (s_specParam == SPAR_RSSI) ? s_msm.rssi : read_spec_param();
}

static void add_scan_point(void) {
  if (s_specParam == SPAR_RSSI) {
    SP_AddPoint(&s_msm);
  } else {
    Measurement disp = s_msm;
    disp.rssi = s_specValue;
    SP_AddPoint(&disp);
  }

  s_scanF += RADIO_StepF10At(s_range.step);
  if (s_scanF > s_range.end) {
    if (s_mode == MODE_PEAKS) {
      update_peaks();
      update_markers_from_peaks();
    }
    s_scanF = s_range.start;
    SP_Begin();
    mark_dirty(true);
  } else {
    mark_dirty(false);
  }
}

/* КВ: свип и прослушивание — один тракт (RX0/ПЧ), поэтому на время
 * прослушивания или ручного курсора свип стоит. */
static void update_scan_hf(void) {
  if (s_listening || s_cursorListen)
    return;

  if (s_delay <= DELAY_BLOCKING_MAX_US) {
    RADIO_HfTune(s_scanF);
    __udelay(s_delay);
  } else {
    if (!s_scanAwaitingSettle) {
      RADIO_HfTune(s_scanF);
      s_scanWaitUntil = systick_ms() + (s_delay / 1000u);
      s_scanAwaitingSettle = true;
      return;
    }
    if ((int32_t)(systick_ms() - s_scanWaitUntil) < 0)
      return;
    s_scanAwaitingSettle = false;
  }

  measure();
  add_scan_point();
}

static void update_scan(void) {
  if (s_hfMode) {
    update_scan_hf();
    return;
  }

  if (s_delay <= DELAY_BLOCKING_MAX_US) {
    RADIO_VfoTune(s_scan_rx, s_scanF);
    __udelay(s_delay);
  } else {
    if (!s_scanAwaitingSettle) {
      RADIO_VfoTune(s_scan_rx, s_scanF);
      s_scanWaitUntil = systick_ms() + (s_delay / 1000u);
      s_scanAwaitingSettle = true;
      return;
    }
    if ((int32_t)(systick_ms() - s_scanWaitUntil) < 0)
      return;
    s_scanAwaitingSettle = false;
  }

  uint32_t measuredF = s_scanF;
  measure();

  /* Кандидат — второй приёмник подтверждает noise/glitch, свип не
   * останавливается. */
  uint32_t stepF = RADIO_StepF10At(s_range.step);
  uint32_t tol = stepF / 2u;
  bool nearListen = s_listening && s_audioOpen &&
                    DeltaF(measuredF, s_listenF) <= stepF;
  if (!s_cursorListen && s_msm.open && !s_verifying && !nearListen &&
      !LOOT_IsSkipped(measuredF, tol ? tol : 1u, false))
    start_verify(measuredF);

  add_scan_point();
}

/* ── Ввод частоты ────────────────────────────────────────────────────────── */

static void input_reset(void) {
  s_ilen = 0;
  s_ifrac = 0;
  s_idot = false;
  s_ibuf[0] = 0;
}

static uint32_t input_int_part(void) {
  uint32_t v = 0;
  for (uint8_t i = 0; i < s_ilen; i++) {
    if (s_ibuf[i] == '.')
      break;
    v = v * 10u + (uint32_t)(s_ibuf[i] - '0');
  }
  return v;
}

static void input_add(uint8_t d) {
  if (s_ilen >= sizeof(s_ibuf) - 2u)
    return;
  if (s_idot && s_ifrac >= 5u)
    return;
  if (!s_idot && s_ilen > 0u && input_int_part() * 10u + d > 1300u) {
    s_ibuf[s_ilen++] = '.';
    s_ibuf[s_ilen] = 0;
    s_idot = true;
    s_ifrac = 0;
  }
  if (s_ilen >= sizeof(s_ibuf) - 2u)
    return;
  s_ibuf[s_ilen++] = (char)('0' + d);
  s_ibuf[s_ilen] = 0;
  if (s_idot)
    s_ifrac++;
}

static void input_dot(void) {
  if (s_idot || s_ilen == 0u || s_ilen >= sizeof(s_ibuf) - 2u)
    return;
  s_ibuf[s_ilen++] = '.';
  s_ibuf[s_ilen] = 0;
  s_idot = true;
  s_ifrac = 0;
}

static void input_back(void) {
  if (!s_ilen)
    return;
  s_ilen--;
  if (s_ibuf[s_ilen] == '.') {
    s_idot = false;
    s_ifrac = 0;
  } else if (s_idot && s_ifrac > 0u) {
    s_ifrac--;
  }
  s_ibuf[s_ilen] = 0;
}

static uint32_t input_value(void) {
  uint32_t ip = 0, fr = 0;
  uint8_t fd = 0;
  bool dot = false;
  for (uint8_t i = 0; i < s_ilen; i++) {
    char c = s_ibuf[i];
    if (c == '.') {
      dot = true;
    } else if (c >= '0' && c <= '9') {
      if (dot) {
        fr = fr * 10u + (uint32_t)(c - '0');
        fd++;
      } else {
        ip = ip * 10u + (uint32_t)(c - '0');
      }
    }
  }
  uint32_t v = ip * MHZ;
  if (fd > 5u)
    fd = 5u;
  v += fr * POW10[5u - fd];
  return v;
}

static void input_start(InputMode m) {
  s_input = m;
  input_reset();
  mark_dirty(true);
}

static void input_confirm(void) {
  if (!s_ilen) {
    s_input = IN_NONE;
    return;
  }
  uint32_t f = input_value();
  if (f > ANALYSER_F10_MAX) {
    TOAST_Push("RANGE");
    return;
  }

  if (s_input == IN_MARKER) {
    if (!s_markerA.manual) {
      s_markerA.f = f;
      s_markerA.manual = true;
    } else if (!s_markerB.manual) {
      s_markerB.f = f;
      s_markerB.manual = true;
    } else {
      TOAST_Push("Markers full");
    }
    s_input = IN_NONE;
  } else if (s_input == IN_RANGE_START) {
    s_newStart = f;
    s_input = IN_RANGE_END;
    input_reset();
  } else if (s_input == IN_RANGE_END) {
    if (f > s_newStart) {
      set_range(s_newStart, f);
      s_input = IN_NONE;
    } else {
      TOAST_Push("END>START");
    }
  }
  mark_dirty(true);
}

static void input_key(KEY_Code_t key, KEY_State_t event) {
  if (event == KEY_EVENT_PRESS && key >= KEY_0 && key <= KEY_9) {
    input_add((uint8_t)(key - KEY_0));
    mark_dirty(true);
    return;
  }
  if (event != KEY_EVENT_RELEASE)
    return;
  switch (key) {
  case KEY_STAR:
    input_dot();
    break;
  case KEY_HASH:
    input_back();
    break;
  case KEY_MENU:
  case KEY_PTT:
  case KEY_PTT2:
    input_confirm();
    break;
  case KEY_EXIT:
    s_input = IN_NONE;
    break;
  default:
    break;
  }
  mark_dirty(true);
}

/* ── Клавиши оверлеев ────────────────────────────────────────────────────── */

static bool dbm_tuner_key(KEY_Code_t key) {
  int16_t dbMin = ANALYSERMENU_GetDbmMin();
  int16_t dbMax = ANALYSERMENU_GetDbmMax();
  switch (key) {
  case KEY_2:
    apply_dbm_bounds(dbMin + 1, dbMax, false);
    return true;
  case KEY_8:
    apply_dbm_bounds(dbMin - 1, dbMax, false);
    return true;
  case KEY_3:
    apply_dbm_bounds(dbMin, dbMax + 1, true);
    return true;
  case KEY_9:
    apply_dbm_bounds(dbMin, dbMax - 1, true);
    return true;
  default:
    return false;
  }
}

static bool sq_tuner_key(KEY_Code_t key) {
  if (s_specParam != SPAR_RSSI) {
    switch (key) {
    case KEY_1:
    case KEY_7: {
      VMinMax pv = SP_GetAutoLevel();
      s_specLine =
          (uint16_t)AdjustU(s_specLine, pv.vMin, pv.vMax, key == KEY_1 ? 1 : -1);
      mark_dirty(true);
      return true;
    }
    case KEY_4:
    case KEY_6:
      set_delay_us(adjust_delay(key == KEY_4 ? 1 : -1));
      return true;
    case KEY_MENU:
      return true;
    default:
      return false;
    }
  }

  switch (key) {
  case KEY_1:
  case KEY_7:
    graphMeasurement = GRAPH_RSSI;
    s_sqEditParam = SQ_EDIT_RSSI;
    s_sq.ro = (uint16_t)AdjustU(s_sq.ro, 0, 255, key == KEY_1 ? 1 : -1);
    s_sq.rc = s_sq.ro > 4 ? s_sq.ro - 4 : 0;
    mark_dirty(true);
    return true;
  case KEY_2:
  case KEY_8:
    graphMeasurement = GRAPH_NOISE;
    s_sqEditParam = SQ_EDIT_NOISE;
    s_sq.no = (uint8_t)AdjustU(s_sq.no, 0, 128, key == KEY_2 ? 1 : -1);
    s_sq.nc = (uint8_t)(s_sq.no + 4);
    mark_dirty(true);
    return true;
  case KEY_3:
  case KEY_9:
    if (glitch_disabled())
      return true;
    graphMeasurement = GRAPH_GLITCH;
    s_sqEditParam = SQ_EDIT_GLITCH;
    s_sq.go = (uint8_t)AdjustU(s_sq.go, 0, 255, key == KEY_3 ? 1 : -1);
    s_sq.gc = (uint8_t)(s_sq.go + 4);
    mark_dirty(true);
    return true;
  case KEY_4:
  case KEY_6:
    set_delay_us(adjust_delay(key == KEY_4 ? 1 : -1));
    return true;
  case KEY_MENU:
    return true;
  default:
    return false;
  }
}

/* ── Клавиши основного экрана ────────────────────────────────────────────── */

static void pan_range_steps(int32_t steps) {
  if (!steps)
    return;
  uint32_t step = RADIO_StepF10At(s_range.step);
  if (!step)
    return;

  uint32_t oldStart = s_range.start;
  uint32_t width = s_range.end - s_range.start;
  int64_t ns = (int64_t)oldStart + (int64_t)steps * (int64_t)step;
  int64_t ne = (int64_t)s_range.end + (int64_t)steps * (int64_t)step;

  if (ns < 0) {
    ne -= ns;
    ns = 0;
  }
  if (ne > (int64_t)ANALYSER_F10_MAX) {
    ns -= (ne - (int64_t)ANALYSER_F10_MAX);
    ne = ANALYSER_F10_MAX;
  }
  if (ns < 0) {
    ns = 0;
    ne = width;
  }
  if (ne <= ns)
    return;

  s_range.start = (uint32_t)ns;
  s_range.end = (uint32_t)ne;

  int32_t actual = (int32_t)(((int64_t)s_range.start - (int64_t)oldStart) /
                             (int64_t)step);
  if (actual <= -LCD_WIDTH || actual >= LCD_WIDTH)
    SP_Init(&s_range);
  else if (actual)
    SP_ShiftGraph((int16_t)-actual);

  SpectrumRange *p = range_peek();
  p->start = s_range.start;
  p->end = s_range.end;
  SP_Begin();
  on_range_changed();
  mark_dirty(true);
}

/* Один шаг стрелки. mult — ускорение при удержании. */
static void cursor_step(int8_t dir, uint8_t mult) {
  uint32_t step = RADIO_StepF10At(s_range.step);
  if (!step)
    return;

  if (s_cursorF < s_range.start || s_cursorF >= s_range.end)
    cursor_center_range();

  int64_t nf =
      (int64_t)s_cursorF + (int64_t)dir * (int64_t)step * (int64_t)mult;
  if (nf < 0)
    nf = 0;
  if (nf > ANALYSER_F10_MAX)
    nf = ANALYSER_F10_MAX;

  int32_t shift = 0;
  if (nf >= (int64_t)s_range.end)
    shift = (int32_t)((nf - (int64_t)s_range.end) / (int64_t)step) + 1;
  else if (nf < (int64_t)s_range.start)
    shift = -(int32_t)(((int64_t)s_range.start - nf) / (int64_t)step) - 1;
  if (shift)
    pan_range_steps(shift);

  if (nf < (int64_t)s_range.start)
    nf = s_range.start;
  if (nf >= (int64_t)s_range.end)
    nf = (s_range.end > step) ? s_range.end - step : s_range.start;

  s_cursorF = (uint32_t)nf;
  CUR_SetF(s_cursorF);
  s_cursorRangeTimeout = systick_ms() + CUR_INFO_TIMEOUT_MS;
  if (s_cursorListen)
    cursor_listen_tune();
  mark_dirty(true);
}

static uint8_t cursor_speed(void) {
  if (s_cursorRepeats <= 2)
    return 1;
  uint8_t sp = (uint8_t)(1u + (s_cursorRepeats - 2u) / 2u);
  return sp > 20u ? 20u : sp;
}

static void zoom_in(void) {
  SpectrumRange z = CUR_GetRange(&s_range, RADIO_StepF10At(s_range.step));
  z.step = s_range.step;
  if (!range_valid(z.start, z.end))
    return;
  range_push(z);
  apply_range_from_peek();
}

static void zoom_out(void) {
  if (s_stack_top == 0)
    return;
  range_pop();
  apply_range_from_peek();
}

static void change_step(int8_t dir) {
  uint8_t n = RADIO_StepCount();
  if (!n)
    return;
  s_range.step = (uint8_t)((s_range.step + n + (dir > 0 ? 1u : n - 1u)) % n);
  range_peek()->step = s_range.step;
  gVfo[gActiveVfo].step = s_range.step;
  SP_Init(&s_range);
  mark_dirty(true);
}

static void capture_and_exit(void) {
  uint32_t f = s_listening ? s_listenF : s_msm.f;
  ANALYSER_Stop();
  if (f && f <= ANALYSER_F10_MAX)
    RADIO_TuneTo(f);
}

/* ── Init / start / stop ─────────────────────────────────────────────────── */

static void init_once(void) {
  if (s_inited)
    return;
  s_inited = true;

  s_range.step = gVfo[gActiveVfo].step;
  uint32_t w = RADIO_StepF10At(s_range.step);
  if (!w)
    w = 1250u;
  uint32_t center = gVfo[gActiveVfo].f10;
  if (!center)
    center = DEFAULT_RANGE_START;
  uint32_t half = (w * LCD_WIDTH) / 2u;
  s_range.start = center > half ? center - half : 0;
  s_range.end = s_range.start + w * LCD_WIDTH;
  if (s_range.end > ANALYSER_F10_MAX) {
    s_range.end = ANALYSER_F10_MAX;
    s_range.start = s_range.end - w * LCD_WIDTH;
  }

  s_stack_top = 0;
  s_stack[0] = s_range;

  s_markerA = (Marker){0};
  s_markerB = (Marker){0};
  s_peaksFound = 0;
  s_showDbmTuner = false;
  s_showSqTuner = false;
  s_autoLevelMode = false;
  s_preciseMode = false;
  s_input = IN_NONE;
  s_specParam = SPAR_RSSI;
  apply_auto_span_for_param();
  sq_apply_level(gVfo[0].sql_value);
  s_lastSquelchLevel = gVfo[0].sql_value;
}

bool ANALYSER_Start(void) {
  if (s_active)
    return true;

  bool hf = RADIO_HfActive();

  init_once();

  /* Старт с другой частоты/диапазона — центруемся на активном VFO, чтобы
   * не остался старый обзор. */
  if (gVfo[gActiveVfo].f10 < s_range.start ||
      gVfo[gActiveVfo].f10 >= s_range.end)
    range_center_on_vfo();

  s_saved[0] = gVfo[0];
  s_saved[1] = gVfo[1];
  s_saved_active = gActiveVfo;

  s_hfMode = hf;
  if (hf) {
    /* RX0 — приёмник ПЧ, RX1 — гетеродин в TX; слушаем тем же RX0. */
    s_scan_rx = 0;
    s_listen_rx = 0;
  } else {
    /* Свип — тем же трактом, что активный VFO: автофильтр переднего плана
     * выбирается по тем же правилам, что в VFO. Второй тракт слушает. */
    s_scan_rx = gActiveVfo ? 1u : 0u;
    s_listen_rx = (uint8_t)(1u - s_scan_rx);
  }

  s_listening = false;
  s_listenF = 0;
  s_listenRssi = 0;
  s_resume_audio = false;
  s_scanAwaitingSettle = false;
  s_verifying = false;
  s_cursorListen = false;
  s_cursorVerifying = false;
  s_cursorF = 0;
  s_audioOpen = false;
  s_specValue = 0;

  s_scanF = s_range.start;
  s_msm.f = s_range.start;

  if (hf) {
    /* Апконвертер уже включён активным VFO: только перестраиваем LO на
     * начало обзора и глушим звук. */
    RADIO_ForceReceiver(0, true);
    RADIO_ForceReceiver(1, true);
    RADIO_HfTune(s_scanF);
    scan_audio_off();
  } else {
    /* Оба тракта — в приём, FM/7k, без звука; выходим из RDA/КВ. */
    RADIO_ScanPrepare();
    RADIO_ForceReceiver(s_scan_rx, true);
    RADIO_ForceReceiver(s_listen_rx, true);

    gVfo[s_scan_rx].f10 = s_range.start;
    gVfo[s_scan_rx].mod = RADIO_MOD_FM;
    gVfo[s_scan_rx].bw = BK4819_FILTER_BW_7k;
    gVfo[s_scan_rx].sql_open = false;
    gVfo[s_listen_rx].f10 = s_range.start;
    gVfo[s_listen_rx].mod = RADIO_MOD_FM;
    gVfo[s_listen_rx].bw = BK4819_FILTER_BW_12k;
    gVfo[s_listen_rx].sql_open = false;

    RADIO_VfoTune(s_scan_rx, s_scanF);

    /* AFC выключаем на время анализа: иначе петля подтягивает PLL к соседней
     * сильной несущей и «смазывает» спектр. RADIO_Apply при выходе вернёт
     * состояние (apply_rx заново вызывает SetModulation). */
    BK4819_SelectReceiver(s_scan_rx);
    BK4819_SetAFC(0);

    /* Второй приёмник: FM/12k, пока беззвучно; включим AF при находке. */
    BK4819_SelectReceiver(s_listen_rx);
    BK4819_SetAFC(0);
    BK4819_SetModulation(MOD_FM);
    BK4819_SetFilterBandwidth(BK4819_FILTER_BW_12k);
    BK4819_SetAGC(true, AUTO_GAIN_INDEX);
    BK4819_SetAF(BK4819_AF_MUTE);
    RADIO_VfoTune(s_listen_rx, s_range.start);

    /* Жёстко гасим AF обоих трактов: у свипующего чипа DAC выключаем совсем,
     * чтобы не слышать «ш-ш» от перестройки; у второго DAC включится только
     * когда гейт подтвердит частоту. */
    scan_audio_off();
    audio_hw_off();
  }

  SPECTRUM_Y = 8;
  SPECTRUM_H = need_split() ? SPECTRUM_H_SPLIT : SPECTRUM_H_FULL;
  SP_Init(&s_range);
  CUR_Reset();
  cursor_center_range();

  if (!hf)
    apply_squelch_preset();
  ANALYSERMENU_SetReceiver(s_scan_rx);

  s_active = true;
  s_dirty = true;
  s_renderAt = 0;
  UI_RequestRedraw();
  return true;
}

void ANALYSER_Stop(void) {
  if (!s_active)
    return;

  s_active = false;
  s_input = IN_NONE;
  s_verifying = false;
  s_cursorVerifying = false;
  s_cursorListen = false;
  s_cursorF = 0;
  if (ANALYSERMENU_IsActive())
    ANALYSERMENU_Toggle();
  s_showDbmTuner = false;
  s_showSqTuner = false;

  audio_hw_off();
  scan_audio_off();
  s_listening = false;

  RADIO_ForceReceiver(s_scan_rx, false);
  RADIO_ForceReceiver(s_listen_rx, false);

  gVfo[0] = s_saved[0];
  gVfo[1] = s_saved[1];
  gActiveVfo = s_saved_active;
  RADIO_Apply();
  s_hfMode = false;

  UI_RequestRedraw();
}

bool ANALYSER_IsActive(void) { return s_active; }

/* ── Клавиши ─────────────────────────────────────────────────────────────── */

void ANALYSER_HandleKey(KEY_Code_t key, KEY_State_t event) {
  if (!s_active)
    return;

  if (s_input != IN_NONE) {
    input_key(key, event);
    return;
  }

  if (ANALYSERMENU_IsActive()) {
    if (ANALYSERMENU_Key(key, event))
      return;
  }

  /* KEY_0 long — меню регистров/настроек анализатора. */
  if (event == KEY_EVENT_HOLD && key == KEY_0) {
    ANALYSERMENU_Toggle();
    UI_RequestRedraw();
    return;
  }
  if (s_showSqTuner && event == KEY_EVENT_RELEASE && key == KEY_0) {
    cycle_spec_param();
    return;
  }

  bool cont = (event == KEY_EVENT_PRESS || event == KEY_EVENT_REPEAT ||
               event == KEY_EVENT_RELEASE || event == KEY_EVENT_HOLD);

  if (s_showDbmTuner && cont && dbm_tuner_key(key))
    return;
  if (s_showSqTuner && cont && sq_tuner_key(key))
    return;

  /* Короткая * в анализаторе — loot. Открываем по нажатию, чтобы отпускание
   * долгой *, которой сюда вошли из VFO, не открывало loot поверх спектра. */
  if (event == KEY_EVENT_PRESS && key == KEY_STAR) {
    if (s_verifying) {
      s_verifying = false;
      if (s_verifyPrevListen)
        tune_listener(s_verifyPrevF);
    }
    s_resume_audio = s_listening;
    s_audioOpen = false;
    LOOT_Open();
    return;
  }

  if (event == KEY_EVENT_RELEASE) {
    if (key == KEY_EXIT) {
      if (s_showSqTuner) {
        s_showSqTuner = false;
        mark_dirty(true);
        return;
      }
      if (s_showDbmTuner) {
        s_showDbmTuner = false;
        mark_dirty(true);
        return;
      }
      if (s_cursorListen) {
        toggle_cursor_listen();
        return;
      }
      if (s_listening) {
        stop_listening();
        return;
      }
      ANALYSER_Stop();
      return;
    }

    if (key == KEY_AB) { /* A/B — тюнер шумодава (как KEY_F в k1-fw) */
      s_showSqTuner = !s_showSqTuner;
      if (s_showSqTuner) {
        s_showDbmTuner = false;
        s_sqEditParam = SQ_EDIT_RSSI;
        graphMeasurement = GRAPH_RSSI;
        uint8_t level = gVfo[s_scan_rx].sql_value;
        if (level == 0)
          level = 1;
        if (level > 10)
          level = 10;
        sq_apply_level(level);
      } else {
        graphMeasurement = GRAPH_RSSI;
      }
      mark_dirty(true);
      return;
    }

    if (key == KEY_5) {
      input_start(IN_RANGE_START);
      return;
    }

    if (key == KEY_6) {
      uint32_t now = systick_ms();
      if (s_key6PendingSingle &&
          (uint32_t)(now - s_key6PendingSingle) < KEY6_DOUBLE_TAP_MS) {
        s_autoLevelMode = !s_autoLevelMode;
        TOAST_Push(s_autoLevelMode ? "Auto level ON" : "Auto level OFF");
        s_key6PendingSingle = 0;
      } else {
        s_key6PendingSingle = now ? now : 1u;
      }
      mark_dirty(true);
      return;
    }

    if (key == KEY_4) { /* вкл/выкл ручное прослушивание курсором */
      toggle_cursor_listen();
      return;
    }

    if (key == KEY_MENU || key == KEY_PTT || key == KEY_PTT2) {
      capture_and_exit();
      return;
    }
  }

  if (event == KEY_EVENT_HOLD) {
    if (key == KEY_5) {
      input_start(IN_MARKER);
      return;
    }
    if (key == KEY_6) {
      s_showDbmTuner = !s_showDbmTuner;
      if (s_showDbmTuner)
        s_showSqTuner = false;
      s_key6PendingSingle = 0;
      mark_dirty(true);
      return;
    }
    if (key == KEY_4) { /* прослушать пик */
      lock_to_peak();
      return;
    }
    if (key == KEY_SIDE1) {
      LOOT_WhitelistLast();
      TOAST_Push("WHITE");
      mark_dirty(true);
      return;
    }
    if (key == KEY_SIDE2) {
      s_preciseMode = !s_preciseMode;
      TOAST_Push(s_preciseMode ? "Precise ON" : "Precise OFF");
      mark_dirty(true);
      return;
    }
  }

  if ((event == KEY_EVENT_PRESS || event == KEY_EVENT_HOLD ||
       event == KEY_EVENT_REPEAT) &&
      (key == KEY_LEFT || key == KEY_RIGHT)) {
    int8_t dir = (key == KEY_RIGHT) ? 1 : -1;
    uint8_t mult = 1;
    if (event == KEY_EVENT_PRESS) {
      s_cursorRepeats = 0;
    } else {
      if (s_cursorRepeats < 255u)
        s_cursorRepeats++;
      mult = cursor_speed();
    }
    cursor_step(dir, mult);
    return;
  }

  if (event == KEY_EVENT_RELEASE) {
    if (key == KEY_SIDE1) {
      LOOT_BlacklistLast();
      TOAST_Push("BLACK");
      mark_dirty(true);
      return;
    }
    if (key == KEY_SIDE2) {
      cycle_mode();
      return;
    }
    return;
  }

  /* Непрерывные/одиночные действия. */
  if (event == KEY_EVENT_PRESS || event == KEY_EVENT_REPEAT) {
    switch (key) {
    case KEY_1:
      set_delay_us(adjust_delay(1));
      return;
    case KEY_7:
      set_delay_us(adjust_delay(-1));
      return;
    case KEY_2:
      zoom_in();
      return;
    case KEY_8:
      zoom_out();
      return;
    case KEY_3:
      change_step(1);
      return;
    case KEY_9:
      change_step(-1);
      return;
    default:
      break;
    }
  }
}

/* ── Update ──────────────────────────────────────────────────────────────── */

void ANALYSER_Update(void) {
  if (!s_active)
    return;

  if (!s_hfMode)
    apply_squelch_preset();
  TOAST_Update();

  if (s_resume_audio) {
    s_resume_audio = false;
    if (s_listening) {
      /* После loot radio_apply мог переоткрыть/заглушить тракты: снова
       * глушим и даём гейту решить, открывать ли звук. */
      scan_audio_off();
      s_audioOpen = false;
      s_gateBad = 0;
      s_gatePollAt = systick_ms();
    }
  }

  /* Одиночный тап KEY_6 → переход на пик, если второй тап не пришёл. */
  if (s_key6PendingSingle) {
    uint32_t now = systick_ms();
    if ((uint32_t)(now - s_key6PendingSingle) >= KEY6_DOUBLE_TAP_MS) {
      s_key6PendingSingle = 0;
      lock_to_peak();
    }
  }

  update_scan();
  verify_tick();
  listener_gate();

  uint32_t now = systick_ms();
  if (s_dirty && (int32_t)(now - s_renderAt) >= 0) {
    s_dirty = false;
    s_renderAt = now + RENDER_MIN_MS;
    UI_RequestRedraw();
  }
}

/* ── Отрисовка ───────────────────────────────────────────────────────────── */

static void print_freq_khz(uint8_t x, uint8_t y, TextPos pos, uint32_t f) {
  PrintSmallEx(x, y, pos, C_FILL, "%u.%03u", f / MHZ, (f / 100u) % 1000u);
}

static void render_bottom_freq(void) {
  bool cursorShown = s_cursorListen ||
                     (int32_t)(systick_ms() - s_cursorRangeTimeout) < 0;

  print_freq_khz(1, LCD_HEIGHT - 2, POS_L, s_range.start);
  print_freq_khz(LCD_WIDTH - 1, LCD_HEIGHT - 2, POS_R, s_range.end);

  if (s_markerA.f && s_markerB.f && !cursorShown) {
    uint32_t dF = DeltaF(s_markerA.f, s_markerB.f);
    PrintSmallEx(LCD_XCENTER, LCD_HEIGHT - 2, POS_C, C_FILL, "d=%u.%03u",
                 dF / MHZ, (dF / 100u) % 1000u);
  } else if (cursorShown) {
    print_freq_khz(LCD_XCENTER, LCD_HEIGHT - 2, POS_C, s_cursorF);
  } else {
    uint32_t cF = s_range.start / 2u + s_range.end / 2u;
    print_freq_khz(LCD_XCENTER, LCD_HEIGHT - 2, POS_C, cF);
  }
}

static void render_sq_tuner(void) {
  const char *labels[] = {"R", "N", "G"};
  uint16_t values[] = {s_sq.ro, s_sq.no, s_sq.go};
  uint8_t rows = glitch_disabled() ? 2 : 3;

  for (uint8_t i = 0; i < rows; i++) {
    uint8_t y = 18 + 6 * i;
    if (i == s_sqEditParam) {
      FillRect(LCD_WIDTH - 30, y - 5, 30, 7, C_FILL);
      PrintSmallEx(LCD_WIDTH - 2, y, POS_R, C_CLEAR, "%s %3u", labels[i],
                   values[i]);
    } else {
      PrintSmallEx(LCD_WIDTH - 2, y, POS_R, C_FILL, "%s %3u", labels[i],
                   values[i]);
    }
  }
}

static void render_dbm_tuner(void) {
  int16_t dbMin = ANALYSERMENU_GetDbmMin();
  int16_t dbMax = ANALYSERMENU_GetDbmMax();

  const uint8_t bw = 62;
  const uint8_t bh = 21;
  const uint8_t bx = LCD_XCENTER - bw / 2;
  const uint8_t by = 10;

  FillRect(bx, by, bw, bh, C_CLEAR);
  DrawRect(bx, by, bw, bh, C_FILL);

  PrintSmallEx(LCD_XCENTER, by + 5, POS_C, C_FILL, "max %4d", dbMax);
  PrintSmallEx(LCD_XCENTER, by + 11, POS_C, C_FILL, "min %4d", dbMin);
  PrintSmallEx(LCD_XCENTER, by + 18, POS_C, C_FILL, "2/8 min 3/9 max");
}

static void render_markers_table(void) {
  uint8_t y0 = SPECTRUM_Y + SPECTRUM_H_SPLIT + SPLIT_GAP;
  const Marker *markers[2] = {&s_markerA, &s_markerB};
  const char labels[2] = {'A', 'B'};

  for (uint8_t i = 0; i < 2; i++) {
    const Marker *m = markers[i];
    if (!m->f)
      continue;

    uint8_t xp = SP_F2X(m->f);
    uint16_t rssi = (xp != 0xFF) ? SP_GetPointRSSI(xp) : 0;
    uint16_t n = (xp != 0xFF) ? SP_GetPointNoise(xp) : 0;
    uint16_t g = (xp != 0xFF) ? SP_GetPointGlitch(xp) : 0;

    uint8_t y = y0 + 5 + i * 6;

    if (m->manual) {
      FillRect(0, y - 5, 6, 6, C_FILL);
      PrintSmallEx(1, y, POS_L, C_CLEAR, "%c", labels[i]);
    } else {
      PrintSmallEx(1, y, POS_L, C_FILL, "%c", labels[i]);
    }
    if (glitch_disabled()) {
      PrintSmallEx(7, y, POS_L, C_FILL, "%u.%03u %3u %3u", m->f / MHZ,
                   m->f / 100u % 1000u, rssi, n);
    } else {
      PrintSmallEx(7, y, POS_L, C_FILL, "%u.%03u %3u %3u %3u", m->f / MHZ,
                   m->f / 100u % 1000u, rssi, n, g);
    }
  }
}

static void draw_rssi_bar(uint16_t rssi, uint8_t y) {
  if (!rssi)
    return;

  const uint8_t H = 6;
  const uint8_t BAR_WIDTH = LCD_WIDTH - 22;
  const uint8_t BAR_BASE = y + H - 1;

  FillRect(0, y, LCD_WIDTH, H, C_CLEAR);

  uint8_t w = (uint8_t)ConvertDomain(rssi, RSSI_MIN, RSSI_MAX, 0, BAR_WIDTH);
  FillRect(0, y + 1, w, 3, C_FILL);
  DrawHLine(0, y + 4, BAR_WIDTH, C_FILL);

  const int16_t dbm_min = Rssi2DBm(RSSI_MIN);
  const int16_t dbm_max = Rssi2DBm(RSSI_MAX);
  for (int16_t r = dbm_min; r < dbm_max; r++) {
    if (r % 10 == 0) {
      FillRect((uint8_t)ConvertDomain(r, dbm_min, dbm_max, 0, BAR_WIDTH),
               (uint8_t)(y + 4 - (r % 50 == 0 ? 2 : 1)), 1,
               r % 50 == 0 ? 2 : 1, C_INVERT);
    }
  }
  PrintSmallEx(LCD_WIDTH - 1, BAR_BASE, POS_R, C_FILL, "%d", Rssi2DBm(rssi));
}

static void render_listen(void) {
  if (!s_listening)
    return;
  uint8_t y0 = SPECTRUM_Y + SPECTRUM_H_SPLIT + SPLIT_GAP;
  PrintMediumEx(LCD_XCENTER, (uint8_t)(y0 + 8), POS_C, C_FILL, "%u.%03u",
                s_listenF / MHZ, (s_listenF / 100u) % 1000u);
  draw_rssi_bar(s_listenRssi, (uint8_t)(y0 + 12));
}

static void render_user_marker(const Marker *m, char label) {
  if (!m->f)
    return;
  uint8_t x = SP_F2X(m->f);
  if (x == 0xFF)
    return;
  SP_RenderArrow(m->f);

  uint8_t ly = SPECTRUM_Y + SPECTRUM_H - 1;
  uint8_t lx = (x + 6 < LCD_WIDTH) ? x + 2 : x - 5;

  if (m->manual) {
    FillRect(lx - 1, ly - 5, 5, 6, C_FILL);
    PrintSmallEx(lx, ly, POS_L, C_CLEAR, "%c", label);
  } else {
    FillRect(lx - 1, ly - 5, 5, 6, C_CLEAR);
    PrintSmallEx(lx, ly, POS_L, C_FILL, "%c", label);
  }
}

static const char *mode_str(void) {
  return s_mode == MODE_PEAKS ? "PK" : "SC";
}

static char overlay_char(void) {
  if (s_showSqTuner)
    return 'Q';
  if (s_showDbmTuner)
    return 'D';
  if (s_cursorListen)
    return 'C';
  if (s_autoLevelMode)
    return 'A';
  return 0;
}

static void render_input(void) {
  const char *labels[] = {"", "START", "END", "MARK"};
  FillRect(0, 52, LCD_WIDTH, 12, C_CLEAR);
  DrawHLine(0, 52, LCD_WIDTH, C_FILL);
  PrintSmallEx(0, 60, POS_L, C_FILL, ">%s_", s_ilen ? s_ibuf : "");
  PrintSmallEx(LCD_WIDTH - 1, 60, POS_R, C_FILL, "%s", labels[s_input]);
}

void ANALYSER_Render(void) {
  if (!s_active)
    return;

  UI_ClearStatus();
  UI_ClearScreen();

  /* Верхняя строка: режим, приёмник, шаг. */
  PrintSmallEx(0, 6, POS_L, C_FILL, "%s A>B", mode_str());
  PrintSmallEx(LCD_WIDTH - 1, 6, POS_R, C_FILL, "%s",
               RADIO_StepName(s_range.step));

  VMinMax v;
  if (s_specParam != SPAR_RSSI) {
    v = SP_GetAutoLevel();
  } else if (s_autoLevelMode) {
    v = SP_GetAutoLevel();
  } else {
    v = (VMinMax){.vMin = DBm2Rssi(ANALYSERMENU_GetDbmMin()),
                  .vMax = DBm2Rssi(ANALYSERMENU_GetDbmMax())};
  }

  SP_Render(&s_range, v);
  if (s_specParam != SPAR_RSSI) {
    PrintSmallEx(LCD_WIDTH - 1, SPECTRUM_Y + 6, POS_R, C_FILL, "%u", v.vMax);
    PrintSmallEx(LCD_WIDTH - 1, SPECTRUM_Y + SPECTRUM_H - 1, POS_R, C_FILL,
                 "%u", v.vMin);
  }

  render_bottom_freq();

  /* Режим / оверлей / задержка / параметр — поверх графика. */
  uint8_t sx = 0;
  PrintSmallEx(sx, 12, POS_L, C_FILL, "%s", mode_str());
  sx += 14;
  char ov = overlay_char();
  if (ov) {
    FillRect(sx - 1, 7, 6, 6, C_FILL);
    PrintSmallEx(sx, 12, POS_L, C_CLEAR, "%c", ov);
    sx += 7;
  }
  PrintSmallEx(sx, 12, POS_L, C_FILL, "%uus", s_delay);
  if (s_specParam != SPAR_RSSI) {
    sx += 26;
    PrintSmallEx(sx, 12, POS_L, C_FILL, "%s", SPAR_NAMES[s_specParam]);
  }
  PrintSmallEx(LCD_WIDTH - 1, 12, POS_R, C_FILL, "%s",
               RADIO_StepName(s_range.step));

  if (s_cursorListen) {
    render_listen();
  } else if (s_mode == MODE_PEAKS) {
    render_markers_table();
  } else {
    render_listen();
  }

  if (s_cursorListen ||
      (int32_t)(systick_ms() - s_cursorRangeTimeout) < 0)
    CUR_Render();

  if (s_showDbmTuner)
    render_dbm_tuner();

  if (!s_showSqTuner) {
    render_user_marker(&s_markerA, 'A');
    render_user_marker(&s_markerB, 'B');
  }

  if (s_showSqTuner) {
    if (s_specParam != SPAR_RSSI) {
      SP_RenderLine(s_specLine, v);
      PrintSmallEx(LCD_WIDTH - 2, 18, POS_R, C_FILL, "%s %3u",
                   SPAR_NAMES[s_specParam], s_specLine);
    } else {
      render_sq_tuner();
      uint16_t threshold = 0;
      switch (s_sqEditParam) {
      case SQ_EDIT_RSSI:
        threshold = s_sq.ro;
        break;
      case SQ_EDIT_NOISE:
        threshold = s_sq.no;
        break;
      case SQ_EDIT_GLITCH:
        threshold = s_sq.go;
        break;
      }
      SP_RenderLine(threshold, v);
    }
  }

  if (s_input != IN_NONE)
    render_input();

  ANALYSERMENU_Draw();
  TOAST_Render();
  ST7565_Blit();
}
