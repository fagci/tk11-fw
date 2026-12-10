#include "test.h"

#include "../driver/bk4819.h"
#include "../driver/debug.h"
#include "../driver/st7565.h"
#include "../driver/systick.h"
#include "../ui/graphics.h"
#include "delay.h"
#include "misc.h"
#include "radio.h"
#include "scan.h"

/* Экран TESTING: оба приёмника в RX/FM/12k, управление напрямую через
 * RADIO_Vfo*, без VFO/сканера/loot. Замер раз в 500 мс; по UART — сводка
 * (r=... n=... g=...) и перебор диапазона с итогом "шагов/с". */

#define TEST_MEAS_MS 500u
#define SWEEP_DEFAULT_STEP_KHZ 25u

static bool s_on;
static bool s_report;
static bool s_dirty;
static uint8_t s_vfo;
static uint32_t s_dwell;
static uint16_t s_margin;
static uint32_t s_next_meas;
static uint16_t s_rssi[2];
static uint8_t s_noise[2];
static uint8_t s_glitch[2];
static uint8_t s_filter[2];
static Vfo s_saved[2];
static uint8_t s_saved_active;

bool TEST_Active(void) { return s_on; }

bool TEST_Enter(void) {
  if (s_on)
    return true;
  s_saved[0] = gVfo[0];
  s_saved[1] = gVfo[1];
  s_saved_active = gActiveVfo;

  RADIO_VfoSetAudio(0, false);
  RADIO_VfoSetAudio(1, false);
  for (uint8_t i = 0; i < 2u; i++) {
    gVfo[i].mod = RADIO_MOD_FM;
    gVfo[i].bw = BK4819_FILTER_BW_12k;
    gVfo[i].sql_open = false;
    gVfo[i].filter = RADIO_ScanFilter(i, gVfo[i].f10);
    s_filter[i] = gVfo[i].filter;
    s_rssi[i] = 0;
    s_noise[i] = 0;
    s_glitch[i] = 0;
  }
  gActiveVfo = 0;
  RADIO_ScanPrepare();
  RADIO_VfoTune(0, gVfo[0].f10);
  RADIO_VfoTune(1, gVfo[1].f10);

  s_dwell = SCAN_Dwell();
  s_margin = SCAN_Margin();
  s_vfo = 0;
  s_next_meas = systick_ms();
  s_on = true;
  s_dirty = true;
  debug_println("[t] testing on");
  return true;
}

void TEST_Exit(void) {
  if (!s_on)
    return;
  RADIO_VfoSetAudio(0, false);
  RADIO_VfoSetAudio(1, false);
  s_on = false;
  s_dirty = false;
  gVfo[0] = s_saved[0];
  gVfo[1] = s_saved[1];
  gActiveVfo = s_saved_active;
  RADIO_Apply();
  debug_println("[t] testing off");
}

void TEST_Tune(uint8_t vfo, uint32_t f10) {
  if (vfo > 1u)
    return;
  s_vfo = vfo;
  gVfo[vfo].f10 = f10;
  TEST_SetFilter(vfo, (int8_t)RADIO_ScanFilter(vfo, f10));
  RADIO_VfoTune(vfo, f10);
  s_dirty = true;
}

/* Точная перестройка: с импульсом VCO-калибровки, как в apply_rx().
 * Нужна для замеров на УВЧ, где одного SetFrequency недостаточно. */
void TEST_RetuneCal(uint8_t vfo) {
  if (vfo > 1u)
    return;
  BK4819_SelectReceiver(vfo);
  BK4819_TuneTo(gVfo[vfo].f10, false);
  delay_ms(2);
  TEST_Measure(vfo, true);
}

void TEST_SetFilter(uint8_t vfo, int8_t filter) {
  if (vfo > 1u)
    return;
  if (filter < 0) {
    uint8_t want = RADIO_ScanFilter(vfo, gVfo[vfo].f10);
    if (s_filter[vfo] != want) {
      s_filter[vfo] = want;
      RADIO_VfoSetFilter(vfo, want);
    }
    return;
  }
  if (filter >= RF_COUNT || s_filter[vfo] == (uint8_t)filter)
    return;
  s_filter[vfo] = (uint8_t)filter;
  RADIO_VfoSetFilter(vfo, s_filter[vfo]);
  s_dirty = true;
}

void TEST_Measure(uint8_t vfo, bool print) {
  if (vfo > 1u)
    return;
  uint16_t r = 0;
  uint8_t n = 0, g = 0;
  RADIO_VfoMeasure(vfo, &r, &n, &g);
  s_rssi[vfo] = r;
  s_noise[vfo] = n;
  s_glitch[vfo] = g;
  s_dirty = true;
  if (print) {
    debug_putc(vfo ? 'B' : 'A');
    debug_putc(' ');
    debug_f10(gVfo[vfo].f10);
    debug_print(" r=");
    debug_u32(r);
    debug_print(" n=");
    debug_u32(n);
    debug_print(" g=");
    debug_u32(g);
    debug_println("");
  }
}

void TEST_SetReport(bool on) {
  s_report = on;
  debug_println(on ? "[t] rpt on" : "[t] rpt off");
}

bool TEST_Report(void) { return s_report; }

uint32_t TEST_Dwell(void) { return s_dwell; }
void TEST_SetDwell(uint32_t us) { s_dwell = us; }
uint16_t TEST_Margin(void) { return s_margin; }
void TEST_SetMargin(uint16_t m) { s_margin = m; }

void TEST_Update(void) {
  if (!s_on)
    return;
  uint32_t now = systick_ms();
  if ((int32_t)(now - s_next_meas) < 0)
    return;
  s_next_meas = now + TEST_MEAS_MS;
  TEST_Measure(0, s_report);
  TEST_Measure(1, s_report);
}

bool TEST_TakeDirty(void) {
  bool d = s_dirty;
  s_dirty = false;
  return d;
}

void TEST_Sweep(uint32_t lo, uint32_t hi, uint32_t step_khz) {
  if (!s_on)
    TEST_Enter();
  if (lo > hi) {
    uint32_t t = lo;
    lo = hi;
    hi = t;
  }
  uint32_t step = (step_khz ? step_khz : SWEEP_DEFAULT_STEP_KHZ) * 100u;
  uint8_t v = s_vfo > 1u ? 0u : s_vfo;
  uint32_t dwell = s_dwell ? s_dwell : 800u;
  uint16_t floor = 0;
  uint8_t warm = 8;
  uint32_t n = 0, hits = 0, f = lo;
  uint16_t peak = 0;
  uint32_t peak_f = 0;

  debug_println("[sw] start");
  uint32_t t0 = systick_ms();
  while (f <= hi) {
    TEST_Tune(v, f);
    __udelay(dwell);
    uint16_t rssi = RADIO_VfoRssi(v);
    if (rssi > peak) {
      peak = rssi;
      peak_f = f;
    }
    if (warm) {
      warm--;
      floor = floor ? (uint16_t)(((uint32_t)floor * 3u + rssi) / 4u) : rssi;
    } else {
      if (!floor)
        floor = rssi;
      if (rssi >= (uint16_t)(floor + s_margin)) {
        hits++;
        uint8_t nz = 0, gl = 0;
        RADIO_VfoMeasure(v, &rssi, &nz, &gl);
        debug_print("[h] ");
        debug_f10(f);
        debug_print(" r=");
        debug_u32(rssi);
        debug_print(" n=");
        debug_u32(nz);
        debug_print(" g=");
        debug_u32(gl);
        debug_println("");
      } else {
        floor = (uint16_t)(((uint32_t)floor * 15u + rssi) / 16u);
      }
    }
    n++;
    if (hi - f < step)
      break;
    f += step;
  }
  uint32_t dt = systick_ms() - t0;
  uint32_t rate = dt ? n * 1000u / dt : 0u;
  debug_print("[sw] n=");
  debug_u32(n);
  debug_print(" ms=");
  debug_u32(dt);
  debug_print(" rate=");
  debug_u32(rate);
  debug_print("/s hit=");
  debug_u32(hits);
  debug_print(" pk=");
  debug_u32(peak);
  debug_putc('@');
  debug_f10(peak_f);
  debug_println("");
}

void TEST_HandleKey(KEY_Code_t key, KEY_State_t event) {
  if (event != KEY_EVENT_RELEASE && event != KEY_EVENT_HOLD)
    return;
  switch (key) {
  case KEY_EXIT:
  case KEY_PTT:
    TEST_Exit();
    break;
  case KEY_SIDE1:
    s_vfo = 0;
    break;
  case KEY_SIDE2:
    s_vfo = 1;
    break;
  default:
    break;
  }
  s_dirty = true;
}

void TEST_Render(void) {
  UI_ClearStatus();
  UI_ClearScreen();

  PrintSmallEx(0, 6, POS_L, C_FILL, "TESTING");
  PrintSmallEx(LCD_WIDTH - 1, 6, POS_R, C_FILL, "d%u g%u", s_dwell,
               s_margin);
  DrawHLine(0, 8, LCD_WIDTH, C_FILL);

  for (uint8_t i = 0; i < 2u; i++) {
    uint8_t fy = i ? 41u : 20u;
    uint8_t my = i ? 48u : 27u;
    PrintMediumEx(0, fy, POS_L, C_FILL, "%c%c", s_vfo == i ? '>' : ' ',
                  i ? 'B' : 'A');
    PrintMediumEx(LCD_WIDTH - 1, fy, POS_R, C_FILL, "%u.%05u",
                  gVfo[i].f10 / MHZ, gVfo[i].f10 % MHZ);
    PrintSmallEx(0, my, POS_L, C_FILL, "F%s %s r%u n%u g%u %c",
                 RADIO_FilterName(s_filter[i]), RADIO_ModName(gVfo[i].mod),
                 s_rssi[i], s_noise[i], s_glitch[i],
                 gVfo[i].sql_open ? 'O' : 'C');
  }

  PrintSmallEx(0, 56, POS_L, C_FILL, "UART ? t=exit");
  PrintSmallEx(LCD_WIDTH - 1, 56, POS_R, C_FILL, "S1/S2=A/B");
  PrintSmallEx(0, 62, POS_L, C_FILL, "m ta tb s d c g");
  PrintSmallEx(LCD_WIDTH - 1, 62, POS_R, C_FILL, "rpt %s",
               s_report ? "ON" : "off");
  ST7565_Blit();
}
