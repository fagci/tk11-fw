#include "scan.h"

#include "../driver/bk4819.h"
#include "../driver/debug.h"
#include "../driver/st7565.h"
#include "../driver/systick.h"
#include "../ui/graphics.h"
#include "bands.h"
#include "loot.h"
#include "delay.h"
#include "misc.h"
#include "radio.h"
#include "save.h"

/* Мультидиапазонный сканер на двух приёмниках. Каналы всех выбранных
 * диапазонов раскладываются в общий список, приёмник v берёт каналы
 * v, v+2, ... — оба тракта загружены равномерно.
 *
 * Быстрый проход идёт по RSSI с плавающим порогом — скользящим минимумом
 * по сегменту диапазона (16 сегментов на диапазон, окно ~255 посещений).
 * Это устойчиво к плотному эфиру и медленному изменению АЧХ/уровня шума:
 * средний RSSI в VHF уезжает вверх и слабые станции перестают превышать
 * порог.
 *
 * Кандидат подтверждается через 20 мс по noise и glitch BK4819 и должен
 * оставаться чистым ещё пять окон по 10 мс (20..70 мс): эти регистры
 * обновляются раз в ~10 мс и сразу после перестройки читаются
 * нулями/недоселёнными, из-за чего одиночный замер на 20 мс ловил шум как
 * сигнал. Сигнал 172.3 — noise 8..20, glitch 0..30; шум/помеха — noise
 * 49..60, glitch 70..100. При подтверждении — удержание/звук.
 * Подтверждённый канал центрируется по максимуму RSSI (см. refine_center):
 * без этого тракт, идущий по нечётным каналам, держится за боковой скат
 * соседнего 172.3125 и сигнал встаёт не на своё место.
 *
 * VHF шаг 12.5 кГц (172.3 попадает на сетку ровно; при 25 кГц промах
 * 10 кГц и шумодав не подтверждает). Фильтр RF — автоматический:
 * 118..470 — F430, 470..760 — F600, 760..1300 — F800 (RX0 выше 118 всегда
 * F430: F150 без калибровки варикапов на 145 даёт провал), отдельно для
 * каждого чипа. */

#define DWELL_US 300u
/* noise/glitch BK4819 после перестройки выходят на режим ~50–70 мс, а первые
 * 10–40 мс читаются «чистыми» (n 49–52, g 24–43) даже на шумном канале, где
 * устоявшийся фон n≥55, g≥80. Поэтому первое подтверждение берём через
 * 20 мс и требуем 6 чистых окон подряд (20..70 мс): шум отсекается, как
 * только регистры доселятся, а не после лишних 40 мс — скан не тормозит. */
#define CONFIRM_MS 20u
#define CONFIRM_STEP_MS 10u
#define CONFIRM_NEED 6u
#define MON_CLOSE_MS 150u
#define HANG_MS 1000u
#define HOLD_MAX_MS 30000u
#define SCAN_MARGIN 8u
/* Абсолютные пороги подтверждения. Настоящий сигнал даёт noise 8..44 и
 * glitch 0..40, шум/помеха — noise 49..60, glitch 70..100. */
#define NOISE_MAX 52u
#define GLITCH_MAX 55u
#define WARM_STEPS 8u
#define FLOOR_BUCKETS 16u
#define HOLD_MAX_F 0xFFF0u
#define DEFAULT_STEP_IDX 10u

/* Тюнинг через UART (console.c): выдержка на частоте, пауза перед
 * подтверждением, запас RSSI над плавающим порогом и запас шумодава
 * относительно плавающего шума. */
static uint32_t s_dwell_us = DWELL_US;
static uint32_t s_confirm_ms = CONFIRM_MS;
static uint16_t s_margin = SCAN_MARGIN;
static uint8_t s_noise_margin = NOISE_MAX;
static uint8_t s_glitch_max = GLITCH_MAX;
static uint8_t s_confirm_need = CONFIRM_NEED;

uint32_t SCAN_Dwell(void) { return s_dwell_us; }
uint32_t SCAN_Confirm(void) { return s_confirm_ms; }
uint16_t SCAN_Margin(void) { return s_margin; }
uint8_t SCAN_NoiseMargin(void) { return s_noise_margin; }
uint8_t SCAN_GlitchMax(void) { return s_glitch_max; }
uint8_t SCAN_ConfirmNeed(void) { return s_confirm_need; }
void SCAN_SetDwell(uint32_t us) {
  if (us >= 50u && us <= 50000u) {
    s_dwell_us = us;
    SAVE_MarkDirty();
  }
}
void SCAN_SetConfirm(uint32_t ms) {
  if (ms >= 10u && ms <= 2000u) {
    s_confirm_ms = ms;
    SAVE_MarkDirty();
  }
}
void SCAN_SetMargin(uint16_t m) {
  if (m <= 128u) {
    s_margin = m;
    SAVE_MarkDirty();
  }
}
void SCAN_SetNoiseMargin(uint8_t m) {
  if (m <= 64u) {
    s_noise_margin = m;
    SAVE_MarkDirty();
  }
}
void SCAN_SetGlitchMax(uint8_t m) {
  if (m <= 128u) {
    s_glitch_max = m;
    SAVE_MarkDirty();
  }
}
void SCAN_SetConfirmNeed(uint8_t n) {
  if (n >= 1u && n <= 10u) {
    s_confirm_need = n;
    SAVE_MarkDirty();
  }
}

#define EDIT_MAX_INT 1300u
#define EDIT_MAX_FRAC 5u

#define SEL_ROWS 7u
#define SEL_Y0 13u
#define SEL_DY 6u

typedef struct {
  uint32_t f;
  uint32_t lo;
  uint32_t hi;
  uint32_t step;
  uint32_t k; /* индекс канала в общем списке выбранных диапазонов */
  uint32_t close_at;
  uint32_t hold_at;
  uint32_t confirm_at;
  uint32_t hang_at;
  uint32_t cps_t0;
  uint16_t cps_steps;
  uint16_t cps;
  uint16_t rssi;
  uint16_t cf_r; /* последний замер подтверждения (для UART-диагностики) */
  uint8_t noise;
  uint8_t glitch;
  uint8_t cf_n, cf_g;
  uint8_t cf_hits; /* сколько подряд чистых окон уже видели */
  uint8_t band;   /* позиция в s_run[] */
  uint8_t bucket; /* сегмент диапазона для плавающих порогов */
  uint8_t filter;
  uint8_t step_idx;
  bool hold;
  bool pending;
  bool hang;
} RxScan;

static RxScan s_rx[2];

/* Плавающие пороги RSSI/шума — на каждый приёмник, диапазон и сегмент
 * диапазона. Сегменты нужны, потому что АЧХ/шум плавно меняются по частоте:
 * один порог на весь VHF даёт ложные срабатывания на краях и пропуски в
 * тихих участках. */
static uint16_t s_floor_rssi[2][BAND_LIST_MAX][FLOOR_BUCKETS];
static uint8_t s_warm[2][BAND_LIST_MAX][FLOOR_BUCKETS];
static uint8_t s_age[2][BAND_LIST_MAX][FLOOR_BUCKETS];

/* Разбиение выбранных диапазонов на каналы: приёмник v берёт каналы
 * v, v+2, v+4, ... — оба тракта делят нагрузку поровну независимо от того,
 * сколько диапазонов выбрано. */
static uint32_t s_band_start[BAND_LIST_MAX];
static uint32_t s_band_count[BAND_LIST_MAX];
static uint32_t s_total;

static bool s_active;
static bool s_sel;
static uint8_t s_sel_idx;
/* s_split больше не нужен: каналы всех выбранных диапазонов делятся между
 * приёмниками подряд (v, v+2, ...), а не по половинам одного диапазона. */

static uint8_t s_sel_top;
static uint8_t s_run[BAND_LIST_MAX];
static uint8_t s_run_n;
static bool s_dirty;
static uint16_t s_hits;

static uint32_t s_new_lo;
static bool s_edit;
static bool s_edit_hi;
static char s_ebuf[10];
static uint8_t s_elen;
static uint8_t s_efrac;
static bool s_edot;

static Vfo s_saved[2];
static uint8_t s_saved_active;

static uint32_t band_step(uint8_t idx, uint8_t *step_idx) {
  uint8_t s = BANDS_Get(idx)->step;
  if (s >= RADIO_StepCount())
    s = DEFAULT_STEP_IDX;
  uint32_t step = RADIO_StepF10At(s);
  if (!step) {
    s = DEFAULT_STEP_IDX;
    step = RADIO_StepF10At(s);
  }
  *step_idx = s;
  return step;
}

static void cps_tick(RxScan *r) {
  uint32_t now = systick_ms();
  r->cps_steps++;
  uint32_t dt = now - r->cps_t0;
  if (dt >= 500u) {
    r->cps = (uint16_t)((uint32_t)r->cps_steps * 1000u / dt);
    r->cps_steps = 0;
    r->cps_t0 = now;
  }
}

static void rx_load(RxScan *r, uint8_t vfo, uint32_t k) {
  uint8_t b = 0;
  while (b + 1u < s_run_n && k >= s_band_start[b + 1u])
    b++;

  uint32_t off = k - s_band_start[b];
  uint8_t idx = s_run[b];
  ScanBand *band = BANDS_Get(idx);
  uint32_t lo = band->start;
  uint32_t hi = band->end;
  uint8_t step_idx = 0;
  uint32_t st = band_step(idx, &step_idx);

  if (lo > hi)
    hi = lo;

  uint32_t f = lo + off * st;
  if (f > hi)
    f = hi;

  uint32_t span = hi - lo;
  uint32_t bkt = span ? ((f - lo) * FLOOR_BUCKETS) / (span + 1u) : 0u;
  if (bkt >= FLOOR_BUCKETS)
    bkt = FLOOR_BUCKETS - 1u;

  r->band = b;
  r->bucket = (uint8_t)bkt;
  r->lo = lo;
  r->hi = hi;
  r->step = st;
  r->step_idx = step_idx;
  r->f = f;
  r->filter = RADIO_ScanFilter(vfo, f);
  r->noise = 0;
  r->glitch = 0;
  r->cf_hits = 0;
  r->hold = false;
  r->pending = false;
  r->hang = false;
  r->close_at = 0;
}

static void rx_advance(RxScan *r, uint8_t vfo) {
  r->pending = false;
  r->hang = false;
  r->k += 2u;
  if (r->k >= s_total)
    r->k = (vfo < s_total) ? vfo : 0u;
  rx_load(r, vfo, r->k);
}

static void rx_apply_filter(RxScan *r, uint8_t vfo) {
  uint8_t f = RADIO_ScanFilter(vfo, r->f);
  if (f != r->filter) {
    r->filter = f;
    RADIO_VfoSetFilter(vfo, f);
  }
}

/* Подтверждение сигнала по шуму и «дрожанию» (glitch). Оба регистра
 * обновляются раз в ~10 мс, поэтому читать их сразу после перестройки
 * бессмысленно (получим 0); проверяем только после паузы подтверждения.
 * Пороги абсолютные, но разнесены широко: сигнал 172.31 — n=8..20, g=0..30,
 * шум на пустом канале — n>=49, g>=70. */
static bool signal_ok(uint8_t noise, uint8_t glitch) {
  return glitch <= s_glitch_max && noise <= s_noise_margin;
}

/* Центр сигнала. При переборе вверх RSSI-регистр BK4819 обновляется с
 * задержкой, поэтому сигнал, стоящий ровно на 172.300, часто подтверждается
 * на шаг выше (172.3125) — «инерция». Кроме того, второй тракт ходит по
 * нечётным каналам (v, v+2...), а сигнал на чётном попадает к нему только
 * боковым скатом фильтра. Поэтому после подтверждения сравниваем уже
 * устоявшийся RSSI на ±шаг и переносим удержание в реальный максимум. */
#define REFINE_SETTLE_US 2500u
static uint32_t refine_center(uint8_t vfo, RxScan *r, uint16_t base_rssi,
                              uint8_t base_noise, uint8_t base_glitch,
                              uint16_t *out_rssi, uint8_t *out_noise,
                              uint8_t *out_glitch) {
  uint32_t best_f = r->f;
  uint16_t best = base_rssi;
  uint8_t bn = base_noise, bg = base_glitch;
  int32_t step = (int32_t)r->step;
  for (int8_t d = -1; d <= 1; d += 2) {
    int32_t nf = (int32_t)r->f + d * step;
    if (nf < (int32_t)r->lo || nf > (int32_t)r->hi)
      continue;
    RADIO_VfoTune(vfo, (uint32_t)nf);
    __udelay(REFINE_SETTLE_US);
    uint16_t rr = 0;
    uint8_t nn = 0, gg = 0;
    RADIO_VfoMeasure(vfo, &rr, &nn, &gg);
    if (signal_ok(nn, gg) && rr > best) {
      best = rr;
      best_f = (uint32_t)nf;
      bn = nn;
      bg = gg;
    }
  }
  /* Возвращаемся (и даём настройке устояться, чтобы следующий замер
   * шумодава в rx_hold_tick был валидным). */
  RADIO_VfoTune(vfo, best_f);
  __udelay(REFINE_SETTLE_US);
  *out_rssi = best;
  *out_noise = bn;
  *out_glitch = bg;
  return best_f;
}

/* Полоса ПЧ: на переборе узкая (7k), иначе шаг сетки 12.5 кГц меньше полосы
 * 12k и сигнал 172.300 ловится и на соседнем 172.3125 (боковой скат). При
 * удержании расширяем до 12k — звук и loot уже стоят на центре. */
static void rx_set_bw(uint8_t vfo, BK4819_FilterBandwidth_t bw) {
  BK4819_SelectReceiver(vfo);
  BK4819_SetFilterBandwidth(bw);
}

static void rx_scan_tick(RxScan *r, uint8_t vfo) {
  uint32_t now = systick_ms();
  uint8_t b = r->band;
  uint8_t bkt = r->bucket;

  /* После закрытия шумодава стоим на частоте, потом едем дальше. */
  if (r->hang) {
    if ((int32_t)(now - r->hang_at) < 0)
      return;
    r->hang = false;
    r->cps = 0;
    r->cps_steps = 0;
    r->cps_t0 = now;
    rx_advance(r, vfo);
    return;
  }

  /* Пауза подтверждения выдержана — проверяем RSSI+noise+glitch. Одно
   * 10-мс окно на загруженном диапазоне часто оказывается чистым случайно,
   * поэтому требуем несколько чистых окон подряд (сглаживаем «фронт»
   * открытия шумодава). */
  if (r->pending) {
    if ((int32_t)(now - r->confirm_at) < 0)
      return;
    uint16_t rssi = 0;
    uint8_t noise = 0, glitch = 0;
    RADIO_VfoMeasure(vfo, &rssi, &noise, &glitch);
    r->rssi = rssi;
    r->noise = noise;
    r->glitch = glitch;
    r->cf_r = rssi;
    r->cf_n = noise;
    r->cf_g = glitch;
    if (rssi >= (uint16_t)(s_floor_rssi[vfo][b][bkt] + s_margin) &&
        signal_ok(noise, glitch)) {
      if (++r->cf_hits < s_confirm_need) {
        r->confirm_at = now + CONFIRM_STEP_MS;
        return;
      }
      uint32_t bf = refine_center(vfo, r, rssi, noise, glitch, &rssi, &noise,
                                  &glitch);
      r->f = bf;
      r->rssi = rssi;
      r->noise = noise;
      r->glitch = glitch;
      r->hold = true;
      r->pending = false;
      r->close_at = 0;
      r->hold_at = now;
      r->cps = 0;
      r->cps_steps = 0;
      r->cps_t0 = now;
      s_hits++;
      LOOT_Hit(r->f, rssi, RADIO_MOD_FM, BK4819_FILTER_BW_12k);
      rx_set_bw(vfo, BK4819_FILTER_BW_12k);
      RADIO_VfoSetAudio(vfo, true);
      s_dirty = true;
      return;
    }
    if (s_floor_rssi[vfo][b][bkt] < HOLD_MAX_F)
      s_floor_rssi[vfo][b][bkt]++;
    r->pending = false;
    r->cf_hits = 0;
    rx_advance(r, vfo);
    return;
  }

  uint32_t tol = r->step > 1u ? r->step / 2u : 500u;
  if (LOOT_IsSkipped(r->f, tol, false)) {
    rx_advance(r, vfo);
    return;
  }
  rx_apply_filter(r, vfo);
  RADIO_VfoTune(vfo, r->f);
  __udelay(s_dwell_us);

  uint16_t rssi = 0;
  uint8_t noise = 0, glitch = 0;
  RADIO_VfoMeasure(vfo, &rssi, &noise, &glitch);
  r->rssi = rssi;
  r->noise = noise;
  r->glitch = glitch;
  cps_tick(r);

  uint16_t *fr = &s_floor_rssi[vfo][b][bkt];
  uint8_t *warm = &s_warm[vfo][b][bkt];
  uint8_t *age = &s_age[vfo][b][bkt];

  /* Порог RSSI — не среднее, а скользящий минимум по сегменту (~255
   * посещений). В плотном эфире среднее уезжает вверх, и слабая станция
   * 162.975 (+15..20 над локальной базой) перестаёт превышать порог. */
  if (*warm) {
    (*warm)--;
    if (!*fr || rssi < *fr)
      *fr = rssi;
    rx_advance(r, vfo);
    return;
  }

  if (rssi >= (uint16_t)(*fr + s_margin)) {
    /* Кандидат: через паузу подтверждения проверим noise/glitch — сразу
       после перестройки эти регистры ещё не обновились (читаются нулями). */
    r->pending = true;
    r->cf_hits = 0;
    r->confirm_at = now + s_confirm_ms;
    return;
  }

  if (*age == 0) {
    *fr = rssi;
    *age = 255u;
  } else {
    (*age)--;
    if (rssi < *fr)
      *fr = rssi;
  }
  rx_advance(r, vfo);
}

static void rx_hold_tick(RxScan *r, uint8_t vfo) {
  uint16_t rssi = 0;
  uint8_t noise = 0, glitch = 0;
  RADIO_VfoMeasure(vfo, &rssi, &noise, &glitch);
  uint32_t now = systick_ms();
  uint8_t b = r->band;
  uint8_t bkt = r->bucket;
  r->rssi = rssi;
  r->noise = noise;
  r->glitch = glitch;

  bool open = signal_ok(noise, glitch);
  if (open) {
    if ((uint32_t)(now - r->hold_at) < HOLD_MAX_MS) {
      LOOT_Hit(r->f, rssi, RADIO_MOD_FM, BK4819_FILTER_BW_12k);
      r->close_at = 0;
      return;
    }
  } else {
    if (!r->close_at) {
      r->close_at = now ? now : 1u;
      return;
    }
    if ((uint32_t)(now - r->close_at) < MON_CLOSE_MS)
      return;
  }

  RADIO_VfoSetAudio(vfo, false);
  rx_set_bw(vfo, BK4819_FILTER_BW_7k);
  LOOT_Close(r->f);
  r->hold = false;
  r->close_at = 0;
  r->hang = true;
  r->hang_at = now + HANG_MS;
  s_dirty = true;
  r->cps = 0;
  r->cps_steps = 0;
  r->cps_t0 = r->hang_at;
}

static bool scan_start_impl(int8_t only) {
  if (s_active)
    return true;

  uint8_t n = 0;
  if (only >= 0) {
    s_run[0] = (uint8_t)only;
    n = 1;
  } else {
    n = BANDS_CollectScan(s_run, BAND_LIST_MAX);
    if (!n) {
      int8_t idx = BANDS_FindByFreq(gVfo[gActiveVfo].f10);
      if (idx < 0)
        idx = 0;
      s_run[0] = (uint8_t)idx;
      n = 1;
    }
  }

  s_run_n = n;
  s_saved[0] = gVfo[0];
  s_saved[1] = gVfo[1];
  s_saved_active = gActiveVfo;

  /* Плоский список каналов: каждый диапазон занимает свой непрерывный
   * участок, а приёмник v берёт каналы v, v+2, ... */
  s_total = 0;
  for (uint8_t i = 0; i < n; i++) {
    uint8_t step_idx = 0;
    uint32_t st = band_step(s_run[i], &step_idx);
    ScanBand *band = BANDS_Get(s_run[i]);
    uint32_t lo = band->start;
    uint32_t hi = band->end;
    if (lo > hi)
      hi = lo;
    uint32_t cnt = (hi - lo) / st + 1u;
    s_band_start[i] = s_total;
    s_band_count[i] = cnt;
    s_total += cnt;
  }

  for (uint8_t v = 0; v < 2u; v++) {
    for (uint8_t i = 0; i < BAND_LIST_MAX; i++) {
      for (uint8_t j = 0; j < FLOOR_BUCKETS; j++) {
        s_floor_rssi[v][i][j] = 0;
        s_warm[v][i][j] = WARM_STEPS;
        s_age[v][i][j] = 0;
      }
    }
  }

  s_rx[0].k = 0;
  s_rx[1].k = (s_total > 1u) ? 1u : 0u;
  rx_load(&s_rx[0], 0, s_rx[0].k);
  rx_load(&s_rx[1], 1, s_rx[1].k);
  for (uint8_t i = 0; i < 2u; i++) {
    s_rx[i].cps = 0;
    s_rx[i].cps_steps = 0;
    s_rx[i].cps_t0 = systick_ms();
    s_rx[i].rssi = 0;
    gVfo[i].f10 = s_rx[i].f;
    gVfo[i].step = s_rx[i].step_idx;
    gVfo[i].filter = RADIO_ScanFilter(i, s_rx[i].f);
    gVfo[i].mod = RADIO_MOD_FM;
    gVfo[i].bw = BK4819_FILTER_BW_12k;
    gVfo[i].sql_open = false;
    s_rx[i].filter = gVfo[i].filter;
  }
  gActiveVfo = 0;
  RADIO_ScanPrepare();

  s_hits = 0;
  s_active = true;
  s_sel = false;
  s_dirty = true;
  return true;
}

bool SCAN_Start(void) { return scan_start_impl(-1); }

void SCAN_Stop(void) {
  if (!s_active) {
    s_sel = false;
    s_edit = false;
    return;
  }
  RADIO_VfoSetAudio(0, false);
  RADIO_VfoSetAudio(1, false);
  if (s_rx[0].hold)
    LOOT_Close(s_rx[0].f);
  if (s_rx[1].hold)
    LOOT_Close(s_rx[1].f);
  s_active = false;
  s_sel = false;
  s_edit = false;
  s_dirty = false;
  s_rx[0].hold = false;
  s_rx[1].hold = false;
  s_rx[0].pending = false;
  s_rx[1].pending = false;
  s_rx[0].hang = false;
  s_rx[1].hang = false;

  gVfo[0] = s_saved[0];
  gVfo[1] = s_saved[1];
  gActiveVfo = s_saved_active;
  RADIO_Apply();
}

void SCAN_Capture(void) {
  if (!s_active)
    return;
  uint8_t v = s_rx[0].hold ? 0u : (s_rx[1].hold ? 1u : 0u);
  uint32_t f = s_rx[v].f;
  SCAN_Stop();
  RADIO_TuneTo(f);
}

bool SCAN_IsActive(void) { return s_active; }

bool SCAN_UiActive(void) { return s_active || s_sel; }

bool SCAN_TakeDirty(void) {
  bool d = s_dirty;
  s_dirty = false;
  return d;
}

void SCAN_Update(void) {
  if (!s_active || s_sel)
    return;

  uint32_t start = systick_ms();
  for (uint8_t i = 0; i < 3u && s_active && !s_sel; i++) {
    for (uint8_t v = 0; v < 2u; v++) {
      if (s_rx[v].hold)
        rx_hold_tick(&s_rx[v], v);
      else
        rx_scan_tick(&s_rx[v], v);
    }
    if ((uint32_t)(systick_ms() - start) >= 12u)
      break;
  }
}

/* Состояние обоих трактов в UART: f band rssi noise noise_floor rssi_floor
 * cps state. Удобно для отладки с живым эфиром. */
void SCAN_PrintState(void) {
  for (uint8_t i = 0; i < 2u; i++) {
    RxScan *r = &s_rx[i];
    debug_putc(i ? 'B' : 'A');
    debug_putc(' ');
    debug_f10(r->f);
    debug_print(" b=");
    debug_u32(r->band);
    debug_print(" r=");
    debug_u32(r->rssi);
    debug_print(" n=");
    debug_u32(r->noise);
    debug_print(" g=");
    debug_u32(r->glitch);
    debug_print(" cf=");
    debug_u32(r->cf_r);
    debug_putc('/');
    debug_u32(r->cf_n);
    debug_putc('/');
    debug_u32(r->cf_g);
    debug_putc('/');
    debug_u32(r->cf_hits);
    debug_print(" rf=");
    debug_u32(s_floor_rssi[i][r->band][r->bucket]);
    debug_print(" cps=");
    debug_u32(r->cps);
    debug_print(" sql=");
    debug_putc(gVfo[i].sql_open ? 'O' : 'C');
    debug_print(" hw=");
    debug_putc(RADIO_SquelchOpen(i) ? 'O' : 'C');
    debug_println(r->hold ? " HOLD" : (r->pending ? " PEND" : (r->hang ? " HANG" : " RUN")));
  }
}

/* --- Выбор диапазонов --------------------------------------------------- */

static void sel_move(int8_t dir) {
  uint8_t n = BANDS_Count();
  if (!n)
    return;
  if (dir > 0)
    s_sel_idx = (uint8_t)((s_sel_idx + 1u) % n);
  else
    s_sel_idx = (uint8_t)((s_sel_idx + n - 1u) % n);
  if (s_sel_idx < s_sel_top)
    s_sel_top = s_sel_idx;
  else if (s_sel_idx >= s_sel_top + SEL_ROWS)
    s_sel_top = (uint8_t)(s_sel_idx - SEL_ROWS + 1u);
}

static void sel_step(int8_t dir) {
  ScanBand *b = BANDS_Get(s_sel_idx);
  uint8_t n = RADIO_StepCount();
  if (!n)
    return;
  b->step = (uint8_t)((b->step + n + (dir > 0 ? 1u : n - 1u)) % n);
}

static uint32_t num_int_part(void) {
  uint32_t v = 0u;
  for (uint8_t i = 0; i < s_elen; i++) {
    if (s_ebuf[i] == '.')
      break;
    v = v * 10u + (uint32_t)(s_ebuf[i] - '0');
  }
  return v;
}

static void num_reset(void) {
  s_elen = 0u;
  s_efrac = 0u;
  s_edot = false;
  s_ebuf[0] = 0;
}

static void num_add(uint8_t d) {
  if (s_elen >= sizeof(s_ebuf) - 2u)
    return;
  if (s_edot && s_efrac >= EDIT_MAX_FRAC)
    return;
  if (!s_edot && s_elen > 0u && num_int_part() * 10u + d > EDIT_MAX_INT) {
    s_ebuf[s_elen++] = '.';
    s_ebuf[s_elen] = 0;
    s_edot = true;
    s_efrac = 0u;
  }
  if (s_elen >= sizeof(s_ebuf) - 2u)
    return;
  s_ebuf[s_elen++] = (char)('0' + d);
  s_ebuf[s_elen] = 0;
  if (s_edot)
    s_efrac++;
}

static void num_dot(void) {
  if (s_edot || s_elen == 0u || s_elen >= sizeof(s_ebuf) - 2u)
    return;
  s_ebuf[s_elen++] = '.';
  s_ebuf[s_elen] = 0;
  s_edot = true;
  s_efrac = 0u;
}

static void num_back(void) {
  if (!s_elen)
    return;
  s_elen--;
  if (s_ebuf[s_elen] == '.') {
    s_edot = false;
    s_efrac = 0u;
  } else if (s_edot && s_efrac > 0u) {
    s_efrac--;
  }
  s_ebuf[s_elen] = 0;
}

static uint32_t num_value(void) {
  uint32_t ip = 0u;
  uint32_t fr = 0u;
  uint8_t fd = 0u;
  bool dot = false;
  for (uint8_t i = 0; i < s_elen; i++) {
    char c = s_ebuf[i];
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
  uint32_t mul = 1u;
  for (uint8_t i = fd; i < EDIT_MAX_FRAC; i++)
    mul *= 10u;
  return v + fr * mul;
}

static void sel_edit_confirm(void) {
  if (!s_elen) {
    s_edit = false;
    return;
  }
  uint32_t f = num_value();
  if (f > EDIT_MAX_INT * MHZ)
    return;
  if (!s_edit_hi) {
    s_new_lo = f;
    s_edit_hi = true;
    num_reset();
    return;
  }
  if (f <= s_new_lo)
    return;
  ScanBand *b = BANDS_Get(s_sel_idx);
  b->start = s_new_lo;
  b->end = f;
  s_edit = false;
}

static void sel_edit_key(KEY_Code_t key, KEY_State_t event) {
  if (event == KEY_EVENT_PRESS && key >= KEY_0 && key <= KEY_9) {
    num_add((uint8_t)(key - KEY_0));
    return;
  }
  if (event != KEY_EVENT_RELEASE)
    return;
  switch (key) {
  case KEY_STAR:
    num_dot();
    break;
  case KEY_HASH:
    num_back();
    break;
  case KEY_MENU:
  case KEY_PTT:
  case KEY_PTT2:
    sel_edit_confirm();
    break;
  case KEY_EXIT:
    s_edit = false;
    break;
  default:
    break;
  }
}

static void sel_apply(void) {
  s_edit = false;
  if (s_active) {
    uint8_t tmp[BAND_LIST_MAX];
    uint8_t n = BANDS_CollectScan(tmp, BAND_LIST_MAX);
    int8_t only = n ? -1 : (int8_t)s_sel_idx;
    SCAN_Stop();
    scan_start_impl(only);
    return;
  }
  ScanBand *b = BANDS_Get(s_sel_idx);
  RADIO_ApplyBand(b->start, b->step, RADIO_ScanFilter(gActiveVfo, b->start));
  s_sel = false;
}

void SCAN_OpenSelector(void) {
  if (s_sel)
    return;
  if (s_active) {
    for (uint8_t v = 0; v < 2u; v++) {
      if (s_rx[v].hold) {
        RADIO_VfoSetAudio(v, false);
        s_rx[v].hold = false;
        s_rx[v].close_at = 0;
      }
    }
  }
  int8_t idx = BANDS_FindByFreq(gVfo[gActiveVfo].f10);
  s_sel_idx = idx >= 0 ? (uint8_t)idx : 0u;
  s_sel_top = s_sel_idx > 2u ? (uint8_t)(s_sel_idx - 2u) : 0u;
  s_edit = false;
  s_sel = true;
}

static void sel_key(KEY_Code_t key, KEY_State_t event) {
  if (s_edit) {
    sel_edit_key(key, event);
    return;
  }
  if (event != KEY_EVENT_RELEASE)
    return;

  switch (key) {
  case KEY_LEFT:
    sel_move(-1);
    break;
  case KEY_RIGHT:
    sel_move(+1);
    break;
  case KEY_MENU:
    BANDS_ToggleScan(s_sel_idx);
    break;
  case KEY_5:
    s_edit = true;
    s_edit_hi = false;
    s_new_lo = 0;
    num_reset();
    break;
  case KEY_BAND:
    sel_step(+1);
    break;
  case KEY_VM:
    sel_step(-1);
    break;
  case KEY_PTT:
  case KEY_PTT2:
    sel_apply();
    break;
  case KEY_EXIT:
    s_sel = false;
    s_edit = false;
    break;
  default:
    break;
  }
}

/* --- Клавиши сканера ---------------------------------------------------- */

static uint8_t target_rx(void) {
  if (s_rx[0].hold)
    return 0;
  if (s_rx[1].hold)
    return 1;
  return 0;
}

static void skip_current(int8_t dir) {
  uint8_t v = target_rx();
  RxScan *r = &s_rx[v];
  r->pending = false;
  r->hang = false;
  if (r->hold) {
    RADIO_VfoSetAudio(v, false);
    rx_set_bw(v, BK4819_FILTER_BW_7k);
    r->hold = false;
    r->close_at = 0;
  }
  if (dir > 0) {
    rx_advance(r, v);
  } else {
    if (r->k >= 2u) {
      r->k -= 2u;
    } else {
      uint32_t last = v;
      while (last + 2u < s_total)
        last += 2u;
      r->k = last;
    }
    rx_load(r, v, r->k);
  }
}

static void side_list(uint8_t v, bool white) {
  RxScan *r = &s_rx[v];
  if (white)
    LOOT_WhitelistF(r->f);
  else
    LOOT_BlacklistF(r->f);
  if (r->hold) {
    RADIO_VfoSetAudio(v, false);
    rx_set_bw(v, BK4819_FILTER_BW_7k);
    LOOT_Close(r->f);
    r->hold = false;
    r->close_at = 0;
  }
  r->pending = false;
  r->hang = false;
  rx_advance(r, v);
}

static void side_blacklist(uint8_t v) { side_list(v, false); }
static void side_whitelist(uint8_t v) { side_list(v, true); }

void SCAN_HandleKey(KEY_Code_t key, KEY_State_t event) {
  if (s_sel) {
    sel_key(key, event);
    return;
  }
  if (!s_active)
    return;

  if (event == KEY_EVENT_HOLD) {
    switch (key) {
    case KEY_5:
      SCAN_Stop();
      return;
    case KEY_SIDE1:
      side_whitelist(0);
      return;
    case KEY_SIDE2:
      side_whitelist(1);
      return;
    default:
      break;
    }
  }

  if (event != KEY_EVENT_RELEASE)
    return;

  switch (key) {
  case KEY_LEFT:
    skip_current(-1);
    break;
  case KEY_RIGHT:
    skip_current(+1);
    break;
  case KEY_SIDE1:
    side_blacklist(0);
    break;
  case KEY_SIDE2:
    side_blacklist(1);
    break;
  case KEY_BAND:
    SCAN_OpenSelector();
    break;
  case KEY_STAR:
    SCAN_Stop();
    LOOT_Open();
    break;
  case KEY_MENU:
  case KEY_PTT:
    SCAN_Capture();
    break;
  case KEY_EXIT:
    SCAN_Stop();
    break;
  default:
    break;
  }
}

/* --- Отрисовка ---------------------------------------------------------- */

static uint8_t step_decimals(uint32_t step) {
  uint8_t tz = 0u;
  if (!step)
    return 3u;
  while ((step % 10u) == 0u) {
    step /= 10u;
    tz++;
  }
  uint8_t dp = tz >= 5u ? 0u : (uint8_t)(5u - tz);
  if (dp == 4u)
    dp = 5u;
  return dp;
}

static void fmt_mhz(uint32_t f10, uint32_t step, char *out) {
  static const uint32_t pw[] = {1u, 10u, 100u, 1000u, 10000u, 100000u};
  uint8_t dp = step_decimals(step);
  uint32_t ip = f10 / MHZ;
  char tmp[8];
  uint8_t n = 0u;
  do {
    tmp[n++] = (char)('0' + (ip % 10u));
    ip /= 10u;
  } while (ip);
  char *p = out;
  while (n)
    *p++ = tmp[--n];
  if (dp) {
    *p++ = '.';
    uint32_t frac = (f10 % MHZ) / pw[5u - dp];
    for (uint8_t i = dp; i > 0u; i--)
      *p++ = (char)('0' + (frac / pw[i - 1u]) % 10u);
  }
  *p = 0;
}

static void render_sel(void) {
  UI_ClearStatus();
  UI_ClearScreen();

  PrintSmallEx(0, 6, POS_L, C_FILL, "%s", s_active ? "SCAN BANDS" : "BANDS");
  PrintSmallEx(LCD_WIDTH - 1, 6, POS_R, C_FILL, "%u/%u", s_sel_idx + 1u,
               BANDS_Count());
  DrawHLine(0, 8, LCD_WIDTH, C_FILL);

  for (uint8_t r = 0; r < SEL_ROWS; r++) {
    uint8_t i = (uint8_t)(s_sel_top + r);
    if (i >= BANDS_Count())
      break;
    ScanBand *b = BANDS_Get(i);
    uint8_t y = (uint8_t)(SEL_Y0 + 1u + r * SEL_DY);
    PrintSmallEx(0, y, POS_L, C_FILL, "%c%c%s", i == s_sel_idx ? '>' : ' ',
                 b->scan ? '*' : ' ', b->name);
    PrintSmallEx(40, y, POS_L, C_FILL, "%u.%03u-%u.%03u", b->start / MHZ,
                 (b->start % MHZ) / 100u, b->end / MHZ,
                 (b->end % MHZ) / 100u);
    PrintSmallEx(LCD_WIDTH - 1, y, POS_R, C_FILL, "%s",
                 RADIO_StepName(b->step));
  }

  PrintSmallEx(0, 56, POS_L, C_FILL, "MENU=SEL 5=EDIT");
  PrintSmallEx(0, 62, POS_L, C_FILL, "BAND=STEP PTT=GO");
  ST7565_Blit();
}

static void render_edit(void) {
  ScanBand *b = BANDS_Get(s_sel_idx);

  UI_ClearStatus();
  UI_ClearScreen();

  PrintSmallEx(0, 6, POS_L, C_FILL, "EDIT %s", b->name);
  PrintSmallEx(LCD_WIDTH - 1, 6, POS_R, C_FILL, "STEP %s",
               RADIO_StepName(b->step));
  DrawHLine(0, 8, LCD_WIDTH, C_FILL);

  uint32_t f = s_elen ? num_value() : (s_edit_hi ? s_new_lo : b->start);
  PrintBiggestDigitsEx(LCD_WIDTH - 1, 26, POS_R, C_FILL, "%u.%05u", f / MHZ,
                       f % MHZ);
  PrintSmallEx(0, 26, POS_L, C_FILL, "%s", s_edit_hi ? "END" : "START");

  PrintSmallEx(0, 36, POS_L, C_FILL, "> %s_", s_ebuf);
  if (s_edit_hi)
    PrintSmallEx(0, 44, POS_L, C_FILL, "START %u.%05u", s_new_lo / MHZ,
                 s_new_lo % MHZ);
  PrintSmallEx(0, 56, POS_L, C_FILL, "MENU=OK EXIT=CANCEL");
  PrintSmallEx(0, 62, POS_L, C_FILL, "0-9 *=. #=DEL");
  ST7565_Blit();
}

static const char *rx_state(const RxScan *r) {
  return r->hold ? "HOLD" : r->pending ? "PEND" : r->hang ? "HANG" : "RUN";
}

static void render_scan(void) {
  UI_ClearStatus();
  UI_ClearScreen();

  bool hold = s_rx[0].hold || s_rx[1].hold;
  PrintSmallEx(0, 6, POS_L, C_FILL, "SCAN %s", hold ? "HOLD" : "RUN");
  PrintSmallEx(LCD_WIDTH - 1, 6, POS_R, C_FILL, "A%s B%s",
               RADIO_FilterName(s_rx[0].filter),
               RADIO_FilterName(s_rx[1].filter));
  DrawHLine(0, 8, LCD_WIDTH, C_FILL);

  for (uint8_t i = 0; i < 2u; i++) {
    RxScan *r = &s_rx[i];
    uint8_t fy = i == 0u ? 20u : 43u;
    uint8_t ry = i == 0u ? 27u : 50u;
    uint8_t dy = i == 0u ? 33u : 56u;
    char fb[12], lo[12], hi[12];

    fmt_mhz(r->f, r->step, fb);
    PrintMediumEx(0, fy, POS_L, C_FILL, "%c%c", r->hold ? '>' : ' ',
                  i ? 'B' : 'A');
    PrintMediumEx(LCD_WIDTH - 1, fy, POS_R, C_FILL, "%s", fb);

    fmt_mhz(r->lo, r->step, lo);
    fmt_mhz(r->hi, r->step, hi);
    PrintSmallEx(0, ry, POS_L, C_FILL, "%s-%s", lo, hi);
    PrintSmallEx(LCD_WIDTH - 1, ry, POS_R, C_FILL, "%u/s %s", r->cps,
                 RADIO_StepName(r->step_idx));

    PrintSmallEx(0, dy, POS_L, C_FILL, "r%u n%u g%u t%u", r->rssi, r->noise,
                 r->glitch,
                 (unsigned)(s_floor_rssi[i][r->band][r->bucket] + s_margin));
    PrintSmallEx(LCD_WIDTH - 1, dy, POS_R, C_FILL, "%s", rx_state(r));
  }

  PrintSmallEx(0, 62, POS_L, C_FILL, "BAND=LIST *=LOOT 5=STOP");
  PrintSmallEx(LCD_WIDTH - 1, 62, POS_R, C_FILL, "H%u", s_hits);
  ST7565_Blit();
}

void SCAN_Render(void) {
  if (s_sel) {
    if (s_edit)
      render_edit();
    else
      render_sel();
    return;
  }
  if (s_active)
    render_scan();
}
