#include "scan.h"

#include "../driver/bk4819.h"
#include "../driver/st7565.h"
#include "../driver/systick.h"
#include "../ui/graphics.h"
#include "delay.h"
#include "misc.h"
#include "radio.h"

/* Сканер в духе s0v4/rt860, но на двух приёмниках (вариант 1):
 *   A / RX0 — непрерывно сканирует диапазон и ищет сигнал по RSSI;
 *   B / RX1 — звучит на последней находке, пока noise <= 46.
 * Пока B слушает, A сканирует дальше и запоминает новую находку; B
 * переходит на неё после падения уровня (белый список — не перебиваем).
 * Стрелки — пропуск текущей находки, SIDE1/SIDE2 — чёрный/белый списки. */

#define SCAN_VFO 0u
#define MON_VFO 1u

#define DWELL_DEFAULT_US 1800u
#define CONFIRM_DWELL_US 2500u

#define MON_CLOSE_MS 150u
#define MON_POLL_MS 40u
#define PENDING_MS 2000u
#define MON_SETTLE_US 1500u
#define MON_DROP 60u /* A-B RSSI: ниже — находка только на A (спур) */
#define MON_HYST 16u

#define SCAN_MARGIN 10u /* ~5 дБ над шумом (RSSI: 2 ед. = 1 дБ) */
#define WARM_STEPS 16u

#define LIST_MAX 24u
#define EDIT_MAX_INT 470u
#define EDIT_MAX_FRAC 5u

static bool s_active;
static bool s_mon_open;
static bool s_pending;

static uint32_t s_lo;
static uint32_t s_hi;
static uint32_t s_step;
static uint32_t s_cur;
static uint32_t s_mon_f;
static uint32_t s_pending_f;
static uint32_t s_next_mon;
static uint32_t s_mon_close_at;
static uint32_t s_pending_at;

static uint8_t s_step_idx;
static uint8_t s_filter;
static uint8_t s_warm;
static uint16_t s_scan_rssi;
static uint16_t s_mon_rssi;
static uint16_t s_mon_thr;
static uint16_t s_pending_rssi;

static uint32_t s_band_lo;
static uint32_t s_band_hi;
static uint32_t s_custom_lo;
static uint32_t s_custom_hi;
static uint32_t s_new_lo;
static bool s_custom_valid;
static bool s_edit;
static bool s_edit_hi;
static char s_ebuf[10];
static uint8_t s_elen;
static uint8_t s_efrac;
static bool s_edot;

static uint16_t s_dwell_us = DWELL_DEFAULT_US;
static uint16_t s_floor;
static uint16_t s_hits;

static uint32_t s_black[LIST_MAX];
static uint32_t s_white[LIST_MAX];
static uint8_t s_black_n;
static uint8_t s_white_n;

static Vfo s_saved[2];
static uint8_t s_saved_active;

static bool is_garbage(uint32_t f);

static bool freq_near(uint32_t a, uint32_t b) {
  uint32_t tol = s_step ? s_step / 2u : 500u;
  return (a > b ? a - b : b - a) <= tol;
}

static bool list_has(const uint32_t *list, uint8_t n, uint32_t f) {
  for (uint8_t i = 0; i < n; i++)
    if (freq_near(list[i], f))
      return true;
  return false;
}

static void list_remove(uint32_t *list, uint8_t *n, uint32_t f) {
  for (uint8_t i = 0; i < *n; i++) {
    if (!freq_near(list[i], f))
      continue;
    for (uint8_t j = i; j + 1u < *n; j++)
      list[j] = list[j + 1u];
    (*n)--;
    return;
  }
}

static void list_add(uint32_t *list, uint8_t *n, uint32_t f) {
  if (list_has(list, *n, f))
    return;
  if (*n >= LIST_MAX) {
    for (uint8_t i = 1u; i < LIST_MAX; i++)
      list[i - 1u] = list[i];
    (*n)--;
  }
  list[(*n)++] = f;
}

static bool bl_has(uint32_t f) { return list_has(s_black, s_black_n, f); }
static bool wl_has(uint32_t f) { return list_has(s_white, s_white_n, f); }

static bool freq_allowed(uint32_t f) {
  if (bl_has(f))
    return false;
  if (is_garbage(f) && !wl_has(f))
    return false;
  return true;
}

static uint32_t target_freq(void) {
  if (s_mon_open)
    return s_mon_f;
  if (s_pending)
    return s_pending_f;
  return s_cur;
}

static bool is_garbage(uint32_t f) {
  /* Гармоники ПЧ 13 МГц и сетка 65 кГц — как в rt860/s0v4. */
  return (f % 1300000u) == 0u || (f % 6500u) == 0u;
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
  if (!s_edot && s_elen > 0u &&
      num_int_part() * 10u + d > EDIT_MAX_INT) {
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

static void scan_edit_begin(void) {
  if (!s_active || s_edit)
    return;
  RADIO_VfoSetAudio(MON_VFO, false);
  s_mon_open = false;
  s_pending = false;
  s_new_lo = s_lo;
  s_edit = true;
  s_edit_hi = false;
  num_reset();
}

static void scan_edit_confirm(void) {
  if (!s_elen) {
    s_edit = false;
    return;
  }
  uint32_t f = num_value();
  if (!s_edit_hi) {
    if (f < s_band_lo || f >= s_band_hi)
      return;
    s_new_lo = f;
    s_edit_hi = true;
    num_reset();
    return;
  }
  if (f <= s_new_lo || f > s_band_hi || f < s_new_lo + s_step)
    return;
  s_custom_lo = s_new_lo;
  s_custom_hi = f;
  s_custom_valid = true;
  s_lo = s_custom_lo;
  s_hi = s_custom_hi;
  s_cur = s_lo;
  s_floor = 0u;
  s_warm = WARM_STEPS;
  s_hits = 0u;
  s_edit = false;
}

static void scan_edit_key(KEY_Code_t key, KEY_State_t event) {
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
    scan_edit_confirm();
    break;
  case KEY_EXIT:
    s_edit = false;
    break;
  default:
    break;
  }
}

static bool monitor_tune(uint32_t f, uint16_t a_rssi) {
  RADIO_VfoTune(MON_VFO, f);
  __udelay(MON_SETTLE_US);
  uint16_t b = RADIO_VfoRssi(MON_VFO);
  s_mon_rssi = b;

  /* Подтверждение по уровню: B должен сам увидеть сигнал. Иначе это спур
     только на A, и открываться/зависать на нём не нужно. */
  uint16_t floor_thr = (uint16_t)(s_floor + SCAN_MARGIN / 2u);
  if (b < floor_thr || b + MON_DROP < a_rssi) {
    RADIO_VfoSetAudio(MON_VFO, false);
    s_mon_open = false;
    return false;
  }

  s_mon_thr = b > MON_HYST ? (uint16_t)(b - MON_HYST) : 0u;
  s_mon_f = f;
  s_mon_open = true;
  s_mon_close_at = 0u;
  RADIO_VfoSetAudio(MON_VFO, true);
  return true;
}

static void monitor_hit(uint32_t f, uint16_t a_rssi) {
  if (!s_mon_open) {
    if (monitor_tune(f, a_rssi))
      s_pending = false;
    return;
  }
  if (freq_near(f, s_mon_f))
    return;

  /* B слушает, A продолжает скан. Новую находку запоминаем и отдадим B
     после закрытия текущей (белый список — вообще не перебиваем). */
  if (wl_has(s_mon_f))
    return;
  s_pending_f = f;
  s_pending_rssi = a_rssi;
  s_pending_at = systick_ms();
  s_pending = true;
}

static void monitor_poll(uint32_t now) {
  s_mon_rssi = RADIO_VfoRssi(MON_VFO);

  if (!s_mon_open) {
    if (s_pending && (uint32_t)(now - s_pending_at) > PENDING_MS)
      s_pending = false;
    return;
  }

  /* Прослушивание по уровню (как скан в s0v4): пока B видит сигнал выше
     порога находки с гистерезисом — держим звук. */
  if (s_mon_rssi >= s_mon_thr) {
    s_mon_close_at = 0u;
    return;
  }

  if (!s_mon_close_at) {
    s_mon_close_at = now ? now : 1u;
    return;
  }
  if ((uint32_t)(now - s_mon_close_at) < MON_CLOSE_MS)
    return;

  RADIO_VfoSetAudio(MON_VFO, false);
  s_mon_open = false;
  s_mon_close_at = 0u;

  if (s_pending && (uint32_t)(now - s_pending_at) <= PENDING_MS) {
    monitor_tune(s_pending_f, s_pending_rssi);
    s_pending = false;
  }
}

static void scan_advance(void) {
  if (s_cur + s_step >= s_hi) {
    s_cur = s_lo;
    s_warm = WARM_STEPS;
  } else {
    s_cur += s_step;
  }
}

static void scan_step(void) {
  if (!freq_allowed(s_cur)) {
    scan_advance();
    return;
  }

  RADIO_VfoTune(SCAN_VFO, s_cur);
  __udelay(s_dwell_us);
  uint16_t rssi = RADIO_VfoRssi(SCAN_VFO);
  s_scan_rssi = rssi;

  /* После смены диапазона/шага первые замеры занижены — только калибровка. */
  if (s_warm) {
    s_warm--;
    s_floor = s_floor ? (uint16_t)(((uint32_t)s_floor * 3u + rssi + 2u) / 4u)
                      : rssi;
    scan_advance();
    return;
  }

  if (!s_floor)
    s_floor = rssi;

  uint16_t thr = (uint16_t)(s_floor + SCAN_MARGIN);
  bool open = rssi >= thr;

  if (open) {
    /* Подтверждение: сигнал не должен пропасть за длинную выдержку. */
    __udelay(CONFIRM_DWELL_US);
    uint16_t again = RADIO_VfoRssi(SCAN_VFO);
    s_scan_rssi = again;
    open = again >= thr;
    if (!open && s_floor < 0xFFF0u)
      s_floor++;
  }

  if (!open) {
    /* Шумовой пол учим только по закрытым замерам. */
    s_floor = (uint16_t)(((uint32_t)s_floor * 15u + rssi + 8u) / 16u);
    scan_advance();
    return;
  }

  s_hits++;
  monitor_hit(s_cur, s_scan_rssi);
  scan_advance();
}

static void scan_step_adjust(int dir) {
  uint8_t n = RADIO_StepCount();
  if (!n)
    return;
  if (dir > 0)
    s_step_idx = (uint8_t)((s_step_idx + 1u) % n);
  else
    s_step_idx = (uint8_t)((s_step_idx + n - 1u) % n);

  uint32_t step = RADIO_StepF10At(s_step_idx);
  if (!step)
    return;
  s_step = step;
  s_floor = 0u;
  s_warm = WARM_STEPS;
}

static void skip_from(uint32_t f, int dir) {
  if (s_mon_open || s_pending) {
    RADIO_VfoSetAudio(MON_VFO, false);
    s_mon_open = false;
    s_pending = false;
    s_mon_close_at = 0u;
  }

  if (dir > 0) {
    s_cur = (f + s_step >= s_hi) ? s_lo : f + s_step;
  } else {
    s_cur = (f < s_lo + s_step) ? (s_hi - s_step) : (f - s_step);
  }
  s_floor = 0u;
  s_warm = WARM_STEPS;
}

static void skip_current(int dir) { skip_from(target_freq(), dir); }

static void target_blacklist(void) {
  uint32_t f = target_freq();
  if (bl_has(f)) {
    list_remove(s_black, &s_black_n, f);
    return;
  }
  list_remove(s_white, &s_white_n, f);
  list_add(s_black, &s_black_n, f);
  skip_from(f, +1);
}

static void target_whitelist(void) {
  uint32_t f = target_freq();
  if (wl_has(f)) {
    list_remove(s_white, &s_white_n, f);
    return;
  }
  list_remove(s_black, &s_black_n, f);
  list_add(s_white, &s_white_n, f);
}

bool SCAN_Start(void) {
  if (s_active)
    return true;

  uint32_t lo, hi;
  uint8_t step_idx, filter;
  if (!RADIO_ScanRange(gVfo[gActiveVfo].f10, &lo, &hi, &step_idx, &filter))
    return false;

  s_saved[0] = gVfo[0];
  s_saved[1] = gVfo[1];
  s_saved_active = gActiveVfo;

  s_step_idx = step_idx;
  s_step = RADIO_StepF10At(step_idx);
  if (!s_step) {
    s_step_idx = 11u;
    s_step = RADIO_StepF10At(s_step_idx);
  }
  s_band_lo = lo;
  s_band_hi = hi;
  if (s_custom_valid && s_custom_lo >= lo && s_custom_hi <= hi &&
      s_custom_hi >= s_custom_lo + s_step) {
    s_lo = s_custom_lo;
    s_hi = s_custom_hi;
  } else {
    s_lo = lo;
    s_hi = hi;
  }
  s_cur = s_lo;
  s_filter = filter;

  /* Оба тракта — на тот же диапазон/фильтр; звук закрыт. */
  for (uint8_t i = 0; i < 2u; i++) {
    gVfo[i].f10 = s_lo;
    gVfo[i].filter = filter;
    gVfo[i].mod = RADIO_MOD_FM;
    gVfo[i].bw = BK4819_FILTER_BW_12k;
    gVfo[i].step = s_step_idx;
    gVfo[i].sql_open = false;
  }
  RADIO_Apply();

  s_mon_f = s_lo;
  s_scan_rssi = 0u;
  s_mon_rssi = 0u;
  s_mon_thr = 0u;
  s_mon_open = false;
  s_mon_close_at = 0u;
  s_pending = false;
  s_pending_f = s_lo;
  s_pending_rssi = 0u;
  s_pending_at = 0u;
  s_next_mon = systick_ms();
  s_floor = 0u;
  s_warm = WARM_STEPS;
  s_hits = 0u;
  s_active = true;

  RADIO_VfoSetAudio(SCAN_VFO, false);
  RADIO_VfoSetAudio(MON_VFO, false);

  return true;
}

void SCAN_Stop(void) {
  if (!s_active)
    return;
  s_active = false;
  s_pending = false;
  s_mon_open = false;

  gVfo[0] = s_saved[0];
  gVfo[1] = s_saved[1];
  gActiveVfo = s_saved_active;
  RADIO_Apply();
}

void SCAN_Capture(void) {
  if (!s_active)
    return;
  uint32_t f = s_mon_open ? s_mon_f : s_cur;
  SCAN_Stop();
  RADIO_TuneTo(f);
}

bool SCAN_IsActive(void) { return s_active; }

void SCAN_Update(void) {
  if (!s_active || s_edit)
    return;

  uint32_t now = systick_ms();
  if ((int32_t)(now - s_next_mon) >= 0) {
    s_next_mon = now + MON_POLL_MS;
    monitor_poll(now);
  }

  uint32_t start = now;
  for (uint8_t i = 0u; i < 4u && s_active; i++) {
    scan_step();
    now = systick_ms();
    if ((int32_t)(now - s_next_mon) >= 0) {
      s_next_mon = now + MON_POLL_MS;
      monitor_poll(now);
    }
    if ((uint32_t)(now - start) >= 12u)
      break;
  }
}

void SCAN_HandleKey(KEY_Code_t key, KEY_State_t event) {
  if (!s_active)
    return;
  if (s_edit) {
    scan_edit_key(key, event);
    return;
  }

  if (event == KEY_EVENT_HOLD && key == KEY_5) {
    SCAN_Stop();
    return;
  }

  /* Долгое нажатие: шаг/очистка списков. */
  if (event == KEY_EVENT_HOLD) {
    switch (key) {
    case KEY_LEFT:
      scan_step_adjust(-1);
      return;
    case KEY_RIGHT:
      scan_step_adjust(+1);
      return;
    case KEY_SIDE1:
      s_black_n = 0u;
      return;
    case KEY_SIDE2:
      s_white_n = 0u;
      return;
    default:
      break;
    }
  }

  if (event == KEY_EVENT_REPEAT) {
    if (key == KEY_LEFT)
      scan_step_adjust(-1);
    else if (key == KEY_RIGHT)
      scan_step_adjust(+1);
    return;
  }

  if (event != KEY_EVENT_RELEASE)
    return;

  /* Короткое нажатие: пропуск находки, чёрный список, шаг, выход. */
  switch (key) {
  case KEY_LEFT:
    skip_current(-1);
    break;
  case KEY_RIGHT:
    skip_current(+1);
    break;
  case KEY_SIDE1:
    target_blacklist();
    break;
  case KEY_SIDE2:
    target_whitelist();
    break;
  case KEY_VM:
    scan_step_adjust(+1);
    break;
  case KEY_5:
    scan_edit_begin();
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

static void scan_render_edit(void) {
  UI_ClearStatus();
  UI_ClearScreen();

  PrintSmallEx(0, 6, POS_L, C_FILL, "SCAN %s", s_edit_hi ? "HI" : "LO");
  PrintSmallEx(LCD_WIDTH - 1, 6, POS_R, C_FILL, "%s %s",
               RADIO_FilterName(s_filter), RADIO_StepName(s_step_idx));

  uint32_t f = s_elen ? num_value() : (s_edit_hi ? s_new_lo : s_lo);
  PrintBiggestDigitsEx(LCD_WIDTH - 1, 21, POS_R, C_FILL, "%u.%05u", f / MHZ,
                       f % MHZ);

  PrintSmallEx(0, 26, POS_L, C_FILL, "%s_", s_ebuf);
  PrintSmallEx(0, 33, POS_L, C_FILL, "BAND %u.%03u-%u.%03u", s_band_lo / MHZ,
               (s_band_lo % MHZ) / 1000u, s_band_hi / MHZ,
               (s_band_hi % MHZ) / 1000u);
  if (s_edit_hi)
    PrintSmallEx(0, 41, POS_L, C_FILL, "START %u.%05u", s_new_lo / MHZ,
                 s_new_lo % MHZ);

  PrintSmallEx(0, 62, POS_L, C_FILL, "MENU=OK EXIT=CANCEL");
  ST7565_Blit();
}

void SCAN_Render(void) {
  if (s_edit) {
    scan_render_edit();
    return;
  }

  UI_ClearStatus();
  UI_ClearScreen();

  PrintSmallEx(0, 6, POS_L, C_FILL, "SCAN %s", s_mon_open ? "HOLD" : "RUN");
  PrintSmallEx(LCD_WIDTH - 1, 6, POS_R, C_FILL, "%s %s",
               RADIO_FilterName(s_filter), RADIO_StepName(s_step_idx));

  /* Крупно всегда частота сканирования A — видно, что эфир движется. */
  PrintBiggestDigitsEx(LCD_WIDTH - 1, 21, POS_R, C_FILL, "%u.%05u",
                       s_cur / MHZ, s_cur % MHZ);

  PrintSmallEx(0, 26, POS_L, C_FILL, "B %u.%05u %c", s_mon_f / MHZ,
               s_mon_f % MHZ,
               s_mon_open ? (wl_has(s_mon_f) ? 'W' : 'O') : 'C');
  PrintSmallEx(LCD_WIDTH - 1, 26, POS_R, C_FILL, "M%u", s_mon_rssi);

  PrintSmallEx(0, 33, POS_L, C_FILL, "%u.%03u-%u.%03u", s_lo / MHZ,
               (s_lo % MHZ) / 1000u, s_hi / MHZ, (s_hi % MHZ) / 1000u);
  PrintSmallEx(0, 41, POS_L, C_FILL, "R%u H%u B%u W%u", s_scan_rssi, s_hits,
               s_black_n, s_white_n);
  PrintSmallEx(LCD_WIDTH - 1, 41, POS_R, C_FILL, "%u.%ums",
               s_dwell_us / 1000u, (s_dwell_us % 1000u) / 100u);

  PrintSmallEx(0, 62, POS_L, C_FILL, "5=SET S1=BL S2=WL");

  ST7565_Blit();
}
