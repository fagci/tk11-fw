#include "fc.h"

#include "../driver/bk4819.h"
#include "../driver/debug.h"
#include "../driver/systick.h"
#include "../ui/graphics.h"
#include "bands.h"
#include "delay.h"
#include "loot.h"
#include "measurements.h"
#include "misc.h"
#include "radio.h"
#include "test.h"

/* FC — частотомер на аппаратном счётчике BK4819 (REG_32) с разделением
 * работы между двумя разными чипами:
 *   RX0 = U201 BK4829 (REG_00=0x4829) — аппаратный счётчик частоты
 *        (SetScanFrequency + EnableFrequencyScanEx2), как в k1-fw;
 *   RX1 = U200 BK4819N (REG_00=0x4839) — подтверждение и прослушивание.
 * На 0x4839 скан-движок счётчика не завершается (REG_0D бит15 остаётся 1),
 * поэтому второй приёмник не считает частоту, а независимо проверяет
 * найденную: настраивается на неё и сравнивает RSSI с отстройкой +200 кГц.
 * Подтверждённый кандидат (REQUIRED_HITS попаданий подряд в пределах
 * HIT_TOL) останавливает счётчик, RX1 слушает станцию по шумодаву
 * (noise/glitch), находка пишется в loot. Пропал сигнал — счётчик снова
 * взводится. Результат (при включённой привязке, короткая 4) округляется
 * до шага диапазона. */

#define REQUIRED_HITS 2u
#define HIT_TOL 300u      /* 3 кГц, f10 */
#define HANG_MS 800u
#define HOLD_MAX_MS 30000u
#define MON_CLOSE_MS 150u
#define SETTLE_MS 80u
#define SCREEN_MS 200u
#define NOISE_MAX 52u
#define GLITCH_MAX 55u
#define FC_HZ 0x244u /* порог счётчика REG_32 (как в s0v4/k1-fw) */
#define FC_FM_LO (87u * MHZ)
#define FC_FM_HI (108u * MHZ)
#define FC_FMAX (1300u * MHZ)

#define RX_CNT 0u /* приёмник-счётчик (BK4829) */
#define RX_LIS 1u /* приёмник-подтверждение/прослушивание (BK4819N) */

static struct {
  bool active;
  bool snap;     /* привязка результата к шагу диапазона */
  uint8_t speed; /* 0..3 -> 200/400/800/1600 мс */
  bool scanning; /* счётчик RX0 взведён */
  uint8_t hits;
  uint32_t lastHit;
  uint32_t freq; /* последняя частота от счётчика */
  bool holding;
  uint32_t holdFreq; /* привязанная частота находки */
  uint16_t rssi;     /* RSSI на RX1 */
  uint16_t offRssi;  /* RSSI на отстройке */
  uint8_t noise;
  uint8_t glitch;
  uint32_t holdAt, closeAt, resumeAt, settleAt;
  uint32_t screenAt, lastPoll, scanReadyAt;
  bool dirty;
  uint8_t cntMode; /* отладка: способ инициализации счётчика RX0 */
  uint32_t cntLo;  /* отладка: LO счётчика */
  uint8_t cntFilter; /* отладка: RF-фильтр счётчика (0 = авто) */
  uint16_t hz;       /* отладка: порог счётчика REG_32 */
} s_fc;

static Vfo s_saved[2];
static uint8_t s_saved_active;

static void stop_impl(bool capture);

static const char *fc_state(void) {
  if (s_fc.holding)
    return "HOLD";
  if (s_fc.resumeAt)
    return "HANG";
  if (s_fc.scanning)
    return "SCAN";
  return "STOP";
}

static bool valid_freq(uint32_t f) {
  if (f < 18u * MHZ || f > FC_FMAX) /* ниже 18 МГц — КВ-апконвертер, не сюда */
    return false;
  if (f >= FC_FM_LO && f <= FC_FM_HI) /* FM-вещание — мусор */
    return false;
  return !LOOT_IsSkipped(f, HIT_TOL, false);
}

static uint32_t snap_freq(uint32_t f) {
  if (!s_fc.snap)
    return f;
  int8_t idx = BANDS_FindByFreq(f);
  uint32_t step = idx >= 0 ? RADIO_StepF10At(BANDS_Get((uint8_t)idx)->step) : 0u;
  if (!step)
    step = RADIO_StepF10();
  if (!step)
    return f;
  return RoundToStep(f, step);
}

static void start_counter(void) {
  BK4819_SelectReceiver(RX_CNT);
  uint32_t lo = s_fc.cntLo ? s_fc.cntLo : 145u * MHZ;
  switch (s_fc.cntMode) {
  case 1: /* как s0v4 (BK4819): tune + enable, без SetScanFrequency */
    RADIO_VfoTune(RX_CNT, lo);
    BK4819_SelectReceiver(RX_CNT);
    break;
  case 2: /* только enable (чип уже настроен) */
    break;
  case 3: /* SetFrequency + REG_51, без VCO/RX_TurnOn */
    BK4819_SetFrequency(lo);
    BK4819_WriteRegister(0x51, 0x6F3F);
    break;
  default: /* 0: как k1-fw (BK4829): SetScanFrequency */
    BK4819_SetScanFrequency(lo);
    break;
  }
  /* AFC обязательно выключить: SetModulation(FM) сбрасывает AFC_DIS и AFC
   * уводит PLL от сигнала — счётчик/подтверждение врут (как в k1-fw). */
  BK4819_SetAFC(0);
  BK4819_EnableFrequencyScanEx2(
      (FreqScanTime)(s_fc.speed > 3u ? 3u : s_fc.speed),
      s_fc.hz ? s_fc.hz : FC_HZ);
  s_fc.scanning = true;
  /* Счётчик BK ловит собственные помехи от SPI/дисплея: во время развёртки
   * (200<<speed мс) не дёргаем шину и не перерисовываем экран. */
  s_fc.scanReadyAt =
      systick_ms() + (200u << (s_fc.speed > 3u ? 3u : s_fc.speed)) + 80u;
}

static void stop_counter(void) {
  BK4819_SelectReceiver(RX_CNT);
  BK4819_DisableFrequencyScan();
  BK4819_RX_TurnOn();
  s_fc.scanning = false;
}

/* Подтверждение несущей на втором приёмнике (RX1): RSSI на найденной
 * частоте должен быть заметно выше, чем на 200 кГц в стороне. */
/* Подтверждение несущей на втором приёмнике (RX1): по шумодаву BK на
 * найденной частоте (noise/glitch). RSSI-дельта на/вне частоты при сильном
 * сигнале разваливается (юбка/перегруз), а шумодав устойчив. */
static bool confirm_on_rx1(uint32_t f) {
  uint32_t off = f + 200u * KHZ;
  if (off > FC_FMAX)
    off = f > 200u * KHZ ? f - 200u * KHZ : f;
  RADIO_VfoSetFilter(RX_LIS, RADIO_ScanFilter(RX_LIS, f));
  RADIO_VfoTune(RX_LIS, f);
  __udelay(8000);
  uint16_t on = 0;
  uint8_t noise = 0, glitch = 0;
  RADIO_VfoMeasure(RX_LIS, &on, &noise, &glitch);
  RADIO_VfoTune(RX_LIS, off);
  __udelay(4000);
  s_fc.rssi = on;
  s_fc.noise = noise;
  s_fc.glitch = glitch;
  s_fc.offRssi = RADIO_VfoRssi(RX_LIS);
  /* Подтверждаем, если открыт шумодав (сильный сигнал) ИЛИ RSSI на частоте
   * заметно выше отстройки (слабый сигнал, где шумодав молчит). Внутренняя
   * помеха не проходит ни по одному признаку (RSSI низкий, шумодав закрыт). */
  bool squelch = (noise <= NOISE_MAX && glitch <= GLITCH_MAX);
  bool delta = on > (uint16_t)(s_fc.offRssi + 12u);
  return squelch || delta;
}

static void stop_on_hit(uint32_t f, uint32_t now) {
  stop_counter();
  RADIO_VfoSetFilter(RX_LIS, RADIO_ScanFilter(RX_LIS, f));
  RADIO_VfoTune(RX_LIS, f);
  BK4819_SelectReceiver(RX_LIS);
  BK4819_SetFilterBandwidth(BK4819_FILTER_BW_12k);
  BK4819_SetModulation(MOD_FM);
  RADIO_VfoSetAudio(RX_LIS, true);
  s_fc.holding = true;
  s_fc.holdFreq = snap_freq(f);
  s_fc.holdAt = now;
  s_fc.settleAt = now + SETTLE_MS;
  s_fc.closeAt = 0;
  s_fc.hits = 0;
  LOOT_Hit(s_fc.holdFreq, RADIO_VfoRssi(RX_LIS), RADIO_MOD_FM,
           BK4819_FILTER_BW_12k);
  s_fc.dirty = true;
  debug_print("[fc] hit ");
  debug_f10(s_fc.holdFreq);
  debug_println("");
}

static void handle_result(uint32_t f, uint32_t now) {
  bool ok = valid_freq(f) && confirm_on_rx1(f);
  if (ok && DeltaF(f, s_fc.lastHit) < HIT_TOL)
    s_fc.hits++;
  else
    s_fc.hits = ok ? 1u : 0u;
  s_fc.lastHit = ok ? f : 0u;

  if (s_fc.hits >= REQUIRED_HITS)
    stop_on_hit(f, now);
  else
    start_counter();
}

static void hold_tick(uint32_t now) {
  if ((int32_t)(now - s_fc.settleAt) < 0)
    return;

  uint16_t rssi = 0;
  uint8_t noise = 0, glitch = 0;
  RADIO_VfoMeasure(RX_LIS, &rssi, &noise, &glitch);
  s_fc.rssi = rssi;
  s_fc.noise = noise;
  s_fc.glitch = glitch;

  bool open = (glitch <= GLITCH_MAX && noise <= NOISE_MAX);
  if (open && (uint32_t)(now - s_fc.holdAt) < HOLD_MAX_MS) {
    LOOT_Hit(s_fc.holdFreq, rssi, RADIO_MOD_FM, BK4819_FILTER_BW_12k);
    s_fc.closeAt = 0;
    return;
  }
  if (!open) {
    if (!s_fc.closeAt) {
      s_fc.closeAt = now ? now : 1u;
      return;
    }
    if ((uint32_t)(now - s_fc.closeAt) < MON_CLOSE_MS)
      return;
  }

  RADIO_VfoSetAudio(RX_LIS, false);
  LOOT_Close(s_fc.holdFreq);
  s_fc.holding = false;
  s_fc.closeAt = 0;
  s_fc.resumeAt = now + HANG_MS;
  s_fc.dirty = true;
}

/* Досрочно вернуться к сканированию (пропуск/чёрный-белый список). */
static void resume_scan(void) {
  if (s_fc.holding) {
    RADIO_VfoSetAudio(RX_LIS, false);
    LOOT_Close(s_fc.holdFreq);
  }
  s_fc.holding = false;
  s_fc.closeAt = 0;
  s_fc.resumeAt = 0;
  s_fc.hits = 0;
  s_fc.lastHit = 0;
  start_counter();
  s_fc.dirty = true;
}

bool FC_Start(void) {
  if (s_fc.active)
    return true;
  if (TEST_Active())
    TEST_Exit();
  if (LOOT_IsActive())
    return false;

  s_saved[0] = gVfo[0];
  s_saved[1] = gVfo[1];
  s_saved_active = gActiveVfo;

  s_fc.active = true;
  s_fc.snap = true;
  s_fc.speed = 1u;
  s_fc.scanning = false;
  s_fc.hits = 0;
  s_fc.lastHit = 0;
  s_fc.freq = 0;
  s_fc.holding = false;
  s_fc.holdFreq = 0;
  s_fc.rssi = 0;
  s_fc.offRssi = 0;
  s_fc.noise = 0;
  s_fc.glitch = 0;
  s_fc.holdAt = s_fc.closeAt = s_fc.resumeAt = s_fc.settleAt = 0;
  s_fc.screenAt = 0;
  s_fc.lastPoll = 0;
  s_fc.dirty = true;
  s_fc.cntMode = 0u;
  s_fc.cntFilter = 0u;
  s_fc.hz = FC_HZ;
  s_fc.cntLo = 145u * MHZ;

  for (uint8_t v = 0; v < 2u; v++) {
    gVfo[v].f10 = 145u * MHZ;
    gVfo[v].filter = RADIO_ScanFilter(v, 145u * MHZ);
    gVfo[v].mod = RADIO_MOD_FM;
    gVfo[v].bw = BK4819_FILTER_BW_7k;
    gVfo[v].sql_open = false;
  }
  gActiveVfo = s_saved_active;

  RADIO_ScanPrepare();
  start_counter();
  debug_println("[fc] start");
  return true;
}

static void stop_impl(bool capture) {
  if (!s_fc.active)
    return;
  stop_counter();
  RADIO_VfoSetAudio(0, false);
  RADIO_VfoSetAudio(1, false);
  if (s_fc.holding)
    LOOT_Close(s_fc.holdFreq);

  uint32_t cap = (capture && s_fc.holding) ? s_fc.holdFreq : 0u;
  s_fc.active = false;
  s_fc.holding = false;

  gVfo[0] = s_saved[0];
  gVfo[1] = s_saved[1];
  gActiveVfo = s_saved_active;
  if (cap)
    RADIO_TuneTo(cap);
  else
    RADIO_Apply();
  debug_println("[fc] stop");
}

void FC_Stop(void) { stop_impl(false); }

void FC_SetMode(uint8_t mode) {
  s_fc.cntMode = mode > 3u ? 3u : mode;
  s_fc.hits = 0;
  s_fc.lastHit = 0;
  if (s_fc.active) {
    stop_counter();
    start_counter();
  }
  s_fc.dirty = true;
}

void FC_SetLo(uint32_t f10) {
  if (f10)
    s_fc.cntLo = f10;
  s_fc.hits = 0;
  s_fc.lastHit = 0;
  if (s_fc.active) {
    stop_counter();
    start_counter();
  }
  s_fc.dirty = true;
}

void FC_SetFilter(uint8_t filter) {
  s_fc.cntFilter = filter;
  if (filter < RF_COUNT) {
    gVfo[RX_CNT].filter = RF_COUNT; /* force RADIO_VfoSetFilter to re-apply */
    RADIO_VfoSetFilter(RX_CNT, filter);
  }
  s_fc.hits = 0;
  s_fc.lastHit = 0;
  if (s_fc.active) {
    stop_counter();
    start_counter();
  }
  s_fc.dirty = true;
}

void FC_SetHz(uint16_t hz) {
  if (hz)
    s_fc.hz = hz;
  s_fc.hits = 0;
  s_fc.lastHit = 0;
  if (s_fc.active) {
    stop_counter();
    start_counter();
  }
  s_fc.dirty = true;
}

bool FC_IsActive(void) { return s_fc.active; }

bool FC_TakeDirty(void) {
  bool d = s_fc.dirty;
  s_fc.dirty = false;
  return d;
}

void FC_Update(void) {
  if (!s_fc.active)
    return;
  uint32_t now = systick_ms();
  if ((uint32_t)(now - s_fc.lastPoll) < 2u)
    return;
  s_fc.lastPoll = now;

  /* Плановое обновление экрана — во ВСЕХ состояниях (SCAN/HANG/HOLD), иначе
   * во время «тихой» развёртки и паузы после пропадания экран «замирает». */
  if ((int32_t)(now - s_fc.screenAt) >= 0) {
    s_fc.screenAt = now + SCREEN_MS;
    s_fc.dirty = true;
  }

  if (s_fc.holding) {
    hold_tick(now);
    return;
  }

  if (s_fc.resumeAt) {
    if ((int32_t)(now - s_fc.resumeAt) >= 0) {
      s_fc.resumeAt = 0;
      start_counter();
    }
    return;
  }

  if (s_fc.scanning) {
    /* Тихий режим: во время развёртки не опрашиваем BK по SPI. */
    if ((int32_t)(now - s_fc.scanReadyAt) < 0)
      return;
    uint32_t f = 0;
    BK4819_SelectReceiver(RX_CNT);
    if (BK4819_GetFrequencyScanResult(&f)) {
      s_fc.freq = f;
      s_fc.dirty = true;
      handle_result(f, now);
      if (s_fc.holding)
        return;
    } else {
      /* Ещё не готов — подождём ещё окно развёртки, не опрашивая шину. */
      s_fc.scanReadyAt =
          now + (200u << (s_fc.speed > 3u ? 3u : s_fc.speed)) + 80u;
    }
  }
}

void FC_HandleKey(KEY_Code_t key, KEY_State_t event) {
  if (!s_fc.active)
    return;

  if (event == KEY_EVENT_HOLD) {
    if (key == KEY_STAR) {
      FC_Stop();
      LOOT_Open();
    }
    return;
  }
  if (event != KEY_EVENT_RELEASE)
    return;

  switch (key) {
  case KEY_EXIT:
    FC_Stop();
    break;
  case KEY_MENU:
  case KEY_PTT:
  case KEY_PTT2:
    stop_impl(true);
    break;
  case KEY_STAR:
    FC_Stop();
    LOOT_Open();
    break;
  case KEY_SIDE1:
    if (s_fc.holding) {
      LOOT_BlacklistLast();
      resume_scan();
    }
    break;
  case KEY_SIDE2:
    if (s_fc.holding) {
      LOOT_WhitelistLast();
      resume_scan();
    }
    break;
  case KEY_LEFT:
  case KEY_RIGHT:
    if (s_fc.holding)
      resume_scan();
    break;
  case KEY_4:
    s_fc.snap = !s_fc.snap;
    s_fc.dirty = true;
    break;
  case KEY_5:
    s_fc.speed = (uint8_t)((s_fc.speed + 1u) % 4u);
    if (!s_fc.holding)
      start_counter();
    s_fc.dirty = true;
    break;
  case KEY_1:
    if (s_fc.speed > 0u)
      s_fc.speed--;
    if (!s_fc.holding)
      start_counter();
    s_fc.dirty = true;
    break;
  case KEY_7:
    if (s_fc.speed < 3u)
      s_fc.speed++;
    if (!s_fc.holding)
      start_counter();
    s_fc.dirty = true;
    break;
  default:
    break;
  }
}

void FC_PrintState(void) {
  if (!s_fc.active) {
    debug_println("[fc] off");
    return;
  }
  BK4819_SelectReceiver(RX_CNT);
  uint16_t r32 = BK4819_ReadRegister(BK4819_REG_32);
  debug_print("CNT f=");
  debug_f10(s_fc.freq);
  debug_print(" r=");
  debug_u32(s_fc.rssi);
  debug_print(" o=");
  debug_u32(s_fc.offRssi);
  debug_print(" n=");
  debug_u32(s_fc.noise);
  debug_print(" g=");
  debug_u32(s_fc.glitch);
  debug_print(" h=");
  debug_u32(s_fc.hits);
  debug_print(" r32=");
  debug_u32(r32);
  debug_print(" ");
  debug_print(fc_state());
  debug_println("");
}

void FC_Render(void) {
  UI_ClearStatus();
  UI_ClearScreen();

  PrintSmallEx(0, 6, POS_L, C_FILL, "FC %ums",
               (unsigned)(200u << s_fc.speed));
  PrintSmallEx(LCD_WIDTH - 1, 6, POS_R, C_FILL, "%s%s", fc_state(),
               s_fc.snap ? " SNP" : "");
  DrawHLine(0, 8, LCD_WIDTH, C_FILL);

  uint32_t f = s_fc.holding ? s_fc.holdFreq : s_fc.freq;
  PrintMediumEx(0, 24, POS_L, C_FILL, "CNT");
  PrintMediumEx(LCD_WIDTH - 1, 24, POS_R, C_FILL, "%u.%05u",
                (unsigned)(f / MHZ), (unsigned)(f % MHZ));
  PrintSmallEx(0, 31, POS_L, C_FILL, "r%u o%u n%u g%u", (unsigned)s_fc.rssi,
               (unsigned)s_fc.offRssi, (unsigned)s_fc.noise,
               (unsigned)s_fc.glitch);

  uint32_t lf = s_fc.holding ? s_fc.holdFreq : 0;
  PrintMediumEx(0, 49, POS_L, C_FILL, "RX1");
  PrintMediumEx(LCD_WIDTH - 1, 49, POS_R, C_FILL, "%u.%05u",
                (unsigned)(lf / MHZ), (unsigned)(lf % MHZ));

  PrintSmallEx(0, 56, POS_L, C_FILL, "L%u", (unsigned)LOOT_Size());
  PrintSmallEx(LCD_WIDTH - 1, 56, POS_R, C_FILL, "MENU=VFO");
  PrintSmallEx(0, 62, POS_L, C_FILL, "4=SNP 5=SPD 1/7=SPD");
  ST7565_Blit();
}
