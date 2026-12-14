#include "radio.h"

#include "../driver/bk4819.h"
#include "../driver/debug.h"
#include "../driver/rda5807.h"
#include "../helper/measurements.h"
#include "../driver/systick.h"
#include "delay.h"
#include "gpio.h"
#include "misc.h"
#include "backlight.h"
#include "rxled.h"
#include "save.h"
#include "spi_flash.h"

typedef struct {
  const char *name;
  uint32_t start; /* 10 Гц */
  uint32_t end;   /* 10 Гц, включительно */
  uint8_t step;   /* индекс в STEP_F10 */
  uint8_t mod;    /* RadioMod по умолчанию */
  uint8_t bw;     /* BK4819_FilterBandwidth_t по умолчанию */
} Band;

/* План диапазонов из стокового CPS (chn_freq_rang_Items). Используется для
 * подсказки модуляции/шага при прямом вводе и имени диапазона. Фильтр
 * переднего плана теперь выбирается вручную (BAND). */
static const Band BANDS[] = {
    {"SW/MW", 0u, 1800u * KHZ, 3, RADIO_MOD_AM, BK4819_FILTER_BW_6k},
    {"1.8-18M", 1800u * KHZ, 18000u * KHZ, 5, RADIO_MOD_AM,
     BK4819_FILTER_BW_6k},
    {"18-32M", 18u * MHZ, 32u * MHZ, 5, RADIO_MOD_AM, BK4819_FILTER_BW_6k},
    {"32-76M", 32u * MHZ, 76u * MHZ, 11, RADIO_MOD_FM,
     BK4819_FILTER_BW_12k},
    /* FM-вещание: 100 кГц — ровно шаг сетки RDA5807 (band 0). */
    {"76-108M", 76u * MHZ, 108u * MHZ, 13, RADIO_MOD_FM,
     BK4819_FILTER_BW_12k},
    {"108-136M", 108u * MHZ, 136u * MHZ, 11, RADIO_MOD_AM,
     BK4819_FILTER_BW_12k},
    {"136-174M", 136u * MHZ, 174u * MHZ, 11, RADIO_MOD_FM,
     BK4819_FILTER_BW_12k},
    {"174-350M", 174u * MHZ, 350u * MHZ, 11, RADIO_MOD_FM,
     BK4819_FILTER_BW_12k},
    {"350-400M", 350u * MHZ, 400u * MHZ, 11, RADIO_MOD_FM,
     BK4819_FILTER_BW_12k},
    {"400-470M", 400u * MHZ, 470u * MHZ, 11, RADIO_MOD_FM,
     BK4819_FILTER_BW_12k},
    {"470-580M", 470u * MHZ, 580u * MHZ, 11, RADIO_MOD_FM,
     BK4819_FILTER_BW_12k},
    {"580-760M", 580u * MHZ, 760u * MHZ, 11, RADIO_MOD_FM,
     BK4819_FILTER_BW_12k},
    {"760-1000M", 760u * MHZ, 1000u * MHZ, 11, RADIO_MOD_FM,
     BK4819_FILTER_BW_12k},
    {"1000-1300M", 1000u * MHZ, 1300u * MHZ, 11, RADIO_MOD_FM,
     BK4819_FILTER_BW_12k},
};

#define BAND_COUNT ((uint8_t)ARRAY_SIZE(BANDS))
#define F10_MIN 0u
#define F10_MAX (1300u * MHZ)

static const uint32_t STEP_F10[] = {2,     5,     50,    100,   250,
                                    500,   625,   833,   900,   1000,
                                    1250,  2500,  5000,  10000, 50000};
static const char *const STEP_NAMES[] = {
    "20Hz", "50Hz", "500Hz", "1k",  "2.5k", "5k",  "6.25k", "8.33k",
    "9k",   "10k",  "12.5k", "25k", "50k",  "100k", "500k",
};
#define STEP_COUNT ((uint8_t)ARRAY_SIZE(STEP_F10))

static const char *const MOD_NAMES[RADIO_MOD_COUNT] = {"AM", "FM", "USB",
                                                       "LSB"};
static const char *const BW_NAMES[10] = {"6k",  "7k",  "9k",  "10k", "12k",
                                         "14k", "17k", "20k", "23k", "26k"};
static const char *const FILTER_NAMES[RF_COUNT] = {"SW", "30",  "50", "150",
                                                   "430", "600", "800"};

/* RX0 (VFO A) управляет только 150/430 (снабжение RXV + PIN-диоды).
 * RX1 (VFO B) — всеми фильтрами (SW/MW, 30, 50, 600, 800 + 150/430 PIN). */
static const uint8_t FILTERS_A[] = {RF_150, RF_430};
static const uint8_t FILTERS_B[] = {RF_SW_MW, RF_30,  RF_50, RF_150,
                                    RF_430,   RF_600, RF_800};

Vfo gVfo[2];
uint8_t gActiveVfo;

static uint16_t s_rssi_raw[2];
static uint8_t s_noise_raw[2];
static uint8_t s_glitch_raw[2];
static bool s_rssi_updates = true;
/* Флаги открытия шумодава по RX (аппаратный флаг BK4819 REG_0C bit1),
 * как k1-fw RADIO_CheckSquelch — оттуда же читаются в статусной строке.
 * s_sql_rx[2] заполняется в RADIO_Poll после чтения RSSI каждого тракта. */
static bool s_sql_rx[2];
/* Аудио по шумодаву (как k1-fw RADIO_UpdateSquelch): AF тракта открыт, только
 * когда UI-шумодав включён (sql_open) И аппаратный флаг BK4819 открыт.
 * s_af_valid — последнее применённое состояние, чтобы не дёргать SPI каждый
 * опрос; сбрасывается в radio_apply. */
static bool s_af_valid[2];
static bool s_af_open[2];
/* Монитор (как gMonitorMode в k1-fw): SIDE1/SIDE2 форсируют открытие AF
 * тракта RX0/RX1 независимо от аппаратного флага шумодава. sql_open остаётся
 * «шумодав включён», поэтому скан/FC/панорама (sql_open=false = mute) не
 * затрагиваются. */
static bool s_monitor[2];
/* Multiwatch: false — слушаем только активный VFO (неактивный глушим по AF,
 * флаг sql_open неактивного не трогаем); true — оба тракта по своим
 * шумодавам. Долгое MENU в VFO. */
static bool s_mw = false;
/* Активный VFO в 87..108 МГц FM обслуживает RDA5807 (его пины делятся с
 * клавиатурой), иначе — BK4819. */
static bool s_rda_active;
/* Активный VFO в полосе FM-вещания: AF его BK глушим независимо от того,
 * удалась ли I2C-инициализация RDA. Иначе при NAK на шине BK подмешивает
 * свой (кривой) FM-демод к аудио RDA — слышен свист/писк. */
static bool s_rda_band;
/* BK-тракт погашен (REG_30=0): либо активный VFO отдан RDA5807, либо
 * неактивный тракт не участвует в VFO (multiwatch выключен). */
static bool s_bk_off[2];
/* Временные пользователи неактивного тракта (панорама) держат его
 * включённым, даже если multiwatch выключен. */
static uint8_t s_rx_force;

/* AUDIO_PA_EN = GPIOC11 (LN4898): держим включённым только когда есть
 * реальный звук — открыт AF хотя бы одного BK или играет RDA5807. */
static bool s_pa_on;

static void audio_pa_set(bool on) {
  if (on == s_pa_on)
    return;
  s_pa_on = on;
  if (on)
    GpioSetRegBits(GPIO_C_OUT, GPIOC11);
  else
    GpioClrRegBits(GPIO_C_OUT, GPIOC11);
}

void RADIO_RefreshAudio(void) {
  bool on = RDA5807_AudioActive();
  for (uint8_t i = 0; i < 2u; i++)
    if (!s_bk_off[i] && s_af_open[i])
      on = true;
  audio_pa_set(on);
}

/* Включение/выключение аудиотракта BK в порядке s0v4 (toggleBK4819):
 *   включение — AF DAC/AF, пауза, затем AUDIO_PA_EN;
 *   выключение — сначала AUDIO_PA_EN, пауза, затем AF DAC/AF.
 * Иначе включение/выключение усилителя при живом выходе DAC даёт щелчок
 * (заметно при выходе из сканера, когда тракт переключается целиком). */
#define AUDIO_SETTLE_MS 8u

static void audio_gate_open(uint8_t i, BK4819_AF_Type_t af) {
  bool was_open = s_af_open[i];
  s_af_open[i] = true;
  s_af_valid[i] = true;
  BK4819_SelectReceiver(i);
  if (was_open) {
    /* Тракт уже звучит — меняем только тип AF, без паузы/перещёлкивания PA. */
    BK4819_SetAF(af);
    RADIO_RefreshAudio();
    return;
  }
  BK4819_ToggleAFDAC(true);
  BK4819_SetAF(af);
  delay_ms(AUDIO_SETTLE_MS);
  RADIO_RefreshAudio();
}

static void audio_gate_close(uint8_t i) {
  bool was_open = s_af_open[i];
  s_af_open[i] = false;
  s_af_valid[i] = true;
  if (!was_open)
    return;
  /* PA гасим первым (пока DAC ещё жив), затем пауза и только потом
   * глушим AF/DAC — отключение DAC уже не усиливается. */
  RADIO_RefreshAudio();
  delay_ms(AUDIO_SETTLE_MS);
  BK4819_SelectReceiver(i);
  BK4819_SetAF(BK4819_AF_MUTE);
  BK4819_ToggleAFDAC(false);
}

/* HF/КВ апконвертер. ПЧ = u32MwSwLoFreq из калибровки (flash 0x0A0340),
 * в единицах 10 Гц; сток инициализирует её значением 0x20A760 (21.4 МГц).
 * RX1/BK4819N в TX генерирует LO = f_КВ + ПЧ (PAOUT, пин 17),
 * RX0/BK4829 принимает ПЧ. Значения сняты с открытой прошивки стока. */
#define HF_CAL_ADDR 0x0A0340u
#define HF_IF_DEFAULT (21400u * KHZ)
static uint32_t s_hf_if_f10 = HF_IF_DEFAULT;
static bool s_hf_active;

/* Ключи антенн КВ (проверено на железе): на RX0 нужны RF_5VC (bit4) —
 * питание цепочки RXV→50RXV/30RXV — и 5R_EN (bit2); на RX1 — RF_30EN
 * (bit2, 30RXV ПЧ) и SW/MW (bit4). Итог: REG_33 = 0x8014 на обоих чипах. */
#define HF_RX0_BITS 0x14u
#define HF_RX1_BITS 0x14u

static void hf_cal_init(void) {
  uint32_t v = 0;
  SpiFlashInfoInit();
  if (SpiFlashRead(HF_CAL_ADDR, (uint8_t *)&v, sizeof(v)) == 0 &&
      v >= 1800000u && v <= 10000000u)
    s_hf_if_f10 = v;
  debug_hex("[hf] if_f10", s_hf_if_f10);
}

#define B(n) (1u << (n))
/* База REG_33: бит15 как в дефолте, выходы разрешены (биты 8..14 = 0).
 * RX0: gpio6 не используется -> запрет (бит14); 5R_EN всегда включён. */
#define RX0_BASE (0xC000u | B(2))
#define RX1_BASE (0x8000u)

static uint16_t rx0_bits(void) {
  /* RF_5VC (bit4) и 5R_EN (bit2) питают общий антенный тракт RXV, поэтому
   * держим их всегда. Собственные PIN-диоды/5UC и ключи RX1 — только у
   * реально включённого чипа (REG_30 != 0), иначе погашенный тракт продолжал
   * бы жечь PIN-диоды и варикапы. */
  uint16_t v = (uint16_t)(RX0_BASE | B(4));
  bool on0 = !s_bk_off[0];
  bool on1 = !s_bk_off[1];

  if (on0) {
    if (gVfo[0].filter == RF_150)
      v |= B(5); /* 150_RF1 */
    if (gVfo[0].filter == RF_430)
      v |= B(3) | B(0); /* RF_5UC + 430_RF1 */
  }

  /* Питание варикапных фильтров RX1 (VFO B) идёт с RX0. */
  if (on1 && gVfo[1].filter == RF_430)
    v |= B(3); /* RF_5UC; RF_5VC уже есть */

  return v;
}

static uint16_t rx1_bits(void) {
  uint16_t v = RX1_BASE;
  if (s_bk_off[1])
    return v; /* тракт погашен — его PIN-диоды не нужны */

  switch (gVfo[1].filter) {
  case RF_SW_MW:
    v |= B(4);
    break;
  case RF_30:
    v |= B(2);
    break;
  case RF_50:
    v |= B(0);
    break;
  case RF_150:
    v |= B(5); /* 150_RF2 */
    break;
  case RF_430:
    v |= B(6); /* 430_RF2 */
    break;
  case RF_600:
    v |= B(1);
    break;
  case RF_800:
    v |= B(3);
    break;
  default:
    break;
  }
  return v;
}

static int8_t band_for_freq(uint32_t f10) {
  for (uint8_t i = 0; i < BAND_COUNT; i++) {
    uint32_t end = BANDS[i].end;
    bool last = (i == BAND_COUNT - 1u);
    if (f10 >= BANDS[i].start && (f10 < end || (last && f10 <= end)))
      return (int8_t)i;
  }
  return -1;
}

/* Последнее записанное состояние REG_33 по чипам: ключи диапазонов меняются
 * редко, поэтому писать их на каждую перестройку незачем. */
static uint16_t s_fe_bits[2];
static bool s_fe_valid;

static void apply_frontend(void) {
  uint16_t bits[2] = {rx0_bits(), rx1_bits()};

  if (!s_fe_valid || s_fe_bits[0] != bits[0]) {
    BK4819_SelectReceiver(0);
    BK4819_WriteRegister(BK4819_REG_33, bits[0]);
  }
  if (!s_fe_valid || s_fe_bits[1] != bits[1]) {
    BK4819_SelectReceiver(1);
    BK4819_WriteRegister(BK4819_REG_33, bits[1]);
  }
  s_fe_bits[0] = bits[0];
  s_fe_bits[1] = bits[1];
  s_fe_valid = true;
  BK4819_SelectReceiver(gActiveVfo);
}

static ModulationType driver_mod(uint8_t mod) {
  switch (mod) {
  case RADIO_MOD_AM:
    return MOD_AM;
  case RADIO_MOD_USB:
    return MOD_USB;
  case RADIO_MOD_LSB:
    return MOD_LSB;
  default:
    return MOD_FM;
  }
}

/* Нужен ли BK-тракт i: в КВ оба чипа заняты (RX0 — ПЧ, RX1 — гетеродин в
 * TX), при multiwatch — оба VFO, иначе только активный и явно
 * прослушиваемый через SIDE-монитор. Активный BK в FM-вещании не нужен:
 * его заменяет RDA5807 (LO иначе свистит с LO RDA). */
static bool rx_required(uint8_t i) {
  if (s_hf_active)
    return true;
  if (s_rda_band && i == gActiveVfo)
    return false;
  if (s_rx_force & (uint8_t)(1u << i))
    return true;
  if (s_mw)
    return true;
  return i == gActiveVfo || s_monitor[i];
}

static void apply_rx(uint8_t i) {
  Vfo *v = &gVfo[i];
  BK4819_SelectReceiver(i);
  /* Неактивный тракт гасим в сон (REG_30=0 + REG_37, ~200 мкА по reference
   * driver.c), а не только AF: иначе он продолжает потреблять и его LO
   * шумит в общий тракт. Включаем обратно при multiwatch/мониторе/панораме. */
  if (!rx_required(i)) {
    if (!s_bk_off[i]) {
      BK4819_Sleep();
      s_bk_off[i] = true;
    }
    s_af_open[i] = false;
    s_af_valid[i] = false;
    return;
  }
  if (s_bk_off[i]) {
    BK4819_RX_TurnOn();
    s_bk_off[i] = false;
    s_af_valid[i] = false;
  }
  BK4819_SetModulation(driver_mod(v->mod));
  BK4819_SetAGC(driver_mod(v->mod) != MOD_AM, v->gain);
  BK4819_SetFilterBandwidth((BK4819_FilterBandwidth_t)v->bw);
  if (!s_monitor[i] && !v->sql_open)
    BK4819_SetAF(BK4819_AF_MUTE);
  BK4819_TuneTo(v->f10, false);
  /* Аппаратный шумодав чипа BK4819 полностью как в k1-fw: тип
   * RSSI+noise+glitch (SQ_TYPE_NAMES[0]="RNG"), порог sql.value=4,
   * open/close delay 1. Флаг REG_0C bit1 читается в RADIO_Poll → открытие
   * (RADIO_SquelchOpen), по нему же открывается AF (squelch_update_af). */
  BK4819_SquelchType(SQUELCH_RSSI_NOISE_GLITCH);
  BK4819_Squelch(v->sql_value, v->f10, 1u, 1u);
}

static bool is_hf_active(void) {
  int8_t b = band_for_freq(gVfo[gActiveVfo].f10);
  return b == 0 || b == 1;
}

/* КВ-тракт: RX0 = приёмник ПЧ, RX1 = гетеродин в TX (f + ПЧ).
 * Последовательность REG_30/36/37/47/52/7E повторяет стоковую (0xB7FE/0xBA2A). */
static void apply_hf(uint32_t hf_f10) {
  uint32_t lo_f10 = hf_f10 + s_hf_if_f10;
  ModulationType mod = driver_mod(gVfo[gActiveVfo].mod);

  /* RX0: ПЧ. Аудио открывается по шумодаву в squelch_update_af().
   * REG_33 = RF_5VC+5R_EN: RF_5VC питает RXV→50RXV/30RXV (ключи ANT1). */
  BK4819_SelectReceiver(0);
  /* Переход из FM-вещания (RDA) гасит активный BK целиком; без возврата
   * в RX (REG_30=0) КВ-тракт остаётся немым. */
  if (s_bk_off[0])
    BK4819_RX_TurnOn();
  uint16_t hf_rx0 = (uint16_t)(0x8000u | HF_RX0_BITS);
  if (!s_fe_valid || s_fe_bits[0] != hf_rx0) {
    BK4819_WriteRegister(BK4819_REG_33, hf_rx0);
    s_fe_bits[0] = hf_rx0;
  }
  /* Порядок как в стоке: tune → фильтр ПЧ → модуляция (C6C6). */
  BK4819_TuneTo(s_hf_if_f10, false);
  BK4819_SetModulation(mod);
  /* AM-AGC (как k1-fw: SetAGC(mod!=AM, gain)) — иначе перегруз/свист. */
  BK4819_SetAGC(mod != MOD_AM, gVfo[gActiveVfo].gain);
  /* ПЧ-фильтр как в стоке: B672(chip0, index=2) → REG_43=0x205C. */
  BK4819_WriteRegister(BK4819_REG_43, 0x205C);
  /* Шумодав на RX0 как на VHF/UHF: SetModulation() снова открывает AF, поэтому
   * gate применяет squelch_update_af() после apply_hf. */
  BK4819_SquelchType(SQUELCH_RSSI_NOISE_GLITCH);
  BK4819_Squelch(gVfo[gActiveVfo].sql_value, hf_f10, 1u, 1u);

  /* RX1: LO в TX на f + ПЧ. */
  BK4819_SelectReceiver(1);
  uint16_t hf_rx1 = (uint16_t)(RX1_BASE | HF_RX1_BITS);
  if (!s_fe_valid || s_fe_bits[1] != hf_rx1) {
    BK4819_WriteRegister(BK4819_REG_33, hf_rx1);
    s_fe_bits[1] = hf_rx1;
  }
  BK4819_SetFrequency(lo_f10);
  BK4819_WriteRegister(BK4819_REG_47, 0x6042); /* AF mute */
  BK4819_WriteRegister(BK4819_REG_36, 0x0000);
  BK4819_WriteRegister(0x7E, 0x303E);
  BK4819_WriteRegister(BK4819_REG_52, 0x028F);
  BK4819_WriteRegister(BK4819_REG_37, 0x9D1F);
  BK4819_WriteRegister(BK4819_REG_30, 0x0000);
  BK4819_WriteRegister(BK4819_REG_30, 0xC1FA); /* TX/LO + PA */
  BK4819_WriteRegister(BK4819_REG_36, 0xFFBF); /* PA bias/gain max */

  /* Оба тракта уже перенастроены: признак «BK погашен под RDA» больше не
   * соответствует железу. В кэше REG_33 теперь КВ-ключи. */
  s_bk_off[0] = s_bk_off[1] = false;
  s_fe_valid = true;
}

/* Перестройка КВ-тракта для анализатора/панорамы: RX0 остаётся на ПЧ,
 * RX1-гетеродин уходит на f + ПЧ. Звук глушим: свип не должен «шуршать». */
void RADIO_HfTune(uint32_t f10) {
  if (!s_hf_active)
    return;
  apply_hf(f10);
  BK4819_SelectReceiver(0);
  BK4819_SetAFC(0);
  audio_gate_close(0);
}

/* Лёгкая перестройка КВ-сканера: RX0 уже стоит на ПЧ с AM-демодулятором,
 * поэтому меняем только частоту RX1-гетеродина (f + ПЧ). Импульс VCO-
 * калибровки внутри TuneTo обязателен: без него PLL остаётся на старой
 * калибровке и приём пропадает. */
void RADIO_HfScanTune(uint32_t f10) {
  if (!s_hf_active)
    return;
  BK4819_SelectReceiver(1);
  BK4819_TuneTo(f10 + s_hf_if_f10, false);
  BK4819_SelectReceiver(0);
}

/* Звук КВ-приёмника (RX0/ПЧ) для ручного прослушивания в анализаторе. */
void RADIO_HfSetAudio(bool on) {
  if (!s_hf_active)
    return;
  if (on)
    audio_gate_open(0, BK4819_AF_FM);
  else
    audio_gate_close(0);
}

/* Открытие аудио по шумодаву (аналог k1-fw RADIO_UpdateSquelch): AF тракта
 * (активного, либо обоих при multiwatch) открыт, только когда UI-шумодав
 * включён (sql_open) и аппаратный флаг BK4819 открыт (s_sql_rx, REG_0C bit1).
 * В FM-вещании RDA не вмешиваемся — там AF своим путём. В КВ аудио и
 * шумодав — на RX0 (ПЧ), RX1 там гетеродин в TX. */
static void squelch_update_af(void) {
  if (s_rda_active)
    return;
  uint8_t n = s_hf_active ? 1u : 2u;
  bool changed = false;
  for (uint8_t k = 0; k < n; k++) {
    uint8_t i = s_hf_active ? 0u : k;
    /* Неактивный тракт слушаем только в multiwatch или через SIDE-монитор;
     * погашенный чип не трогаем вообще. */
    if (!s_hf_active && !s_mw && !s_monitor[i] && i != gActiveVfo)
      continue;
    if (s_bk_off[i])
      continue;
    /* sql_open/monitor — у тракта, который слушаем; аппаратный флаг — у
     * физического чипа i (в КВ слушаем RX0, настройки — активного VFO). */
    uint8_t cfg = s_hf_active ? gActiveVfo : i;
    bool open = s_monitor[cfg] || (gVfo[cfg].sql_open && s_sql_rx[i]);
    if (s_af_valid[i] && s_af_open[i] == open)
      continue;
    if (open)
      audio_gate_open(i, BK4819_AF_FM);
    else
      audio_gate_close(i);
    changed = true;
  }
  if (changed)
    BK4819_SelectReceiver(gActiveVfo);
  RADIO_RefreshAudio();
}

/* Полная настройка обоих трактов с учётом КВ-режима. */
static void radio_apply(void) {
  /* Ручной выбор RF-фильтра убран: фильтр всегда по частоте. */
  gVfo[0].filter = RADIO_ScanFilter(0, gVfo[0].f10);
  gVfo[1].filter = RADIO_ScanFilter(1, gVfo[1].f10);

  Vfo *act = &gVfo[gActiveVfo];
  /* FM-вещание 87..108 МГц принимает RDA5807 (BK4819 при этом глушим). */
  bool want_rda = act->f10 >= RDA5807_F10_MIN &&
                  act->f10 <= RDA5807_F10_MAX && act->mod == RADIO_MOD_FM;
  s_rda_band = want_rda;

  if (is_hf_active()) {
    if (s_rda_active) {
      RDA5807_Sleep();
      s_rda_active = false;
    }
    if (!s_hf_active)
      debug_hex("[hf] lo_f10", act->f10 + s_hf_if_f10);
    apply_hf(act->f10);
    s_hf_active = true;
    /* RX1 — гетеродин в TX, своего аудио у него нет. */
    s_af_open[1] = false;
    s_af_valid[1] = false;
  } else {
    if (s_hf_active) {
      /* Выход из КВ: вернуть RX1 из TX в приём. */
      BK4819_SelectReceiver(1);
      BK4819_WriteRegister(BK4819_REG_36, 0x0000);
      BK4819_RX_TurnOn();
      s_hf_active = false;
    }
    if (want_rda)
      s_rda_active = RDA5807_Play(act->f10, !act->sql_open);
    else if (s_rda_active) {
      RDA5807_Sleep();
      s_rda_active = false;
    }
    apply_rx(0);
    apply_rx(1);
    /* REG_33 — после apply_rx: только что погашенные тракты уже в s_bk_off,
     * и их PIN-диоды/питания не включаются зря. */
    apply_frontend();
  }
  BK4819_SelectReceiver(gActiveVfo);

  /* AF по шумодаву (как k1-fw): открыт только при sql_open и аппаратном
   * открытии. Без multiwatch неактивный тракт глушим. Валидность сбрасываем
   * и применяем сейчас; дальше RADIO_Poll пересинхронизирует по свежему
   * флагу REG_0C. */
  s_af_valid[0] = s_af_valid[1] = false;
  if (!s_mw) {
    uint8_t other = gActiveVfo ^ 1u;
    /* SIDE-монитор неактивного тракта оставляем открытым (он же включил
     * чип в rx_required), иначе короткое нажатие SIDE не даёт звука. */
    if (!s_monitor[other])
      audio_gate_close(other);
  }
  squelch_update_af();
  RADIO_RefreshAudio();
  BK4819_SelectReceiver(gActiveVfo);
  bool sq_open = RADIO_SquelchOpen(gActiveVfo);
  RXLED_Set(sq_open);
  BL_OnSquelch(sq_open);
}

void RADIO_Init(void) {
  s_rda_active = false;
  s_rda_band = false;
  s_bk_off[0] = s_bk_off[1] = false;
  s_monitor[0] = s_monitor[1] = false;
  s_rx_force = 0;
  RDA5807_Init();

  BK4819_InitReceiver(0);
  BK4819_RX_TurnOn();
  BK4819_InitReceiver(1);
  BK4819_RX_TurnOn();

  hf_cal_init();

  /* VFO A (RX0): 434 МГц, фильтр 430. */
  gVfo[0].f10 = 434u * MHZ;
  gVfo[0].filter = RF_430;
  gVfo[0].mod = RADIO_MOD_FM;
  gVfo[0].bw = BK4819_FILTER_BW_12k;
  gVfo[0].step = 11;
  gVfo[0].gain = AUTO_GAIN_INDEX;
  gVfo[0].sql_value = 4;
  gVfo[0].sql_open = true;

  /* VFO B (RX1): 145 МГц, фильтр 150. */
  gVfo[1].f10 = 145u * MHZ;
  gVfo[1].filter = RF_150;
  gVfo[1].mod = RADIO_MOD_FM;
  gVfo[1].bw = BK4819_FILTER_BW_12k;
  gVfo[1].step = 11;
  gVfo[1].gain = AUTO_GAIN_INDEX;
  gVfo[1].sql_value = 4;
  gVfo[1].sql_open = true;

  gActiveVfo = 0;
  RADIO_Apply();
}

void RADIO_Restore(const Vfo *a, const Vfo *b, uint8_t active) {
  gVfo[0] = *a;
  gVfo[1] = *b;
  for (uint8_t i = 0; i < 2u; i++) {
    Vfo *v = &gVfo[i];
    if (v->f10 > F10_MAX)
      v->f10 = (i == 0u) ? 434u * MHZ : 145u * MHZ;
    if (v->mod >= RADIO_MOD_COUNT)
      v->mod = RADIO_MOD_FM;
    if (v->bw >= 10u)
      v->bw = BK4819_FILTER_BW_12k;
    if (v->step >= STEP_COUNT)
      v->step = 11u;
    if (v->gain > 31u)
      v->gain = AUTO_GAIN_INDEX;
    if (v->sql_value > 11u)
      v->sql_value = 4u;
    v->filter = RADIO_ScanFilter(i, v->f10);
    /* sql_open не сохраняется: в обычном VFO шумодав всегда включён (AF
     * приоткрывается аппаратным флагом REG_0C). false здесь оставлял звук
     * заглушённым после загрузки настроек, хотя LED/RSSI-бар показывали
     * открытый шумодав. */
    v->sql_open = true;
  }
  gActiveVfo = active < 2u ? active : 0u;
  RADIO_Apply();
}

void RADIO_Apply(void) { radio_apply(); }

void RADIO_Retune(void) { radio_apply(); }

void RADIO_NextStep(int8_t dir) {
  Vfo *v = &gVfo[gActiveVfo];
  int8_t old_band = band_for_freq(v->f10);
  uint32_t step = STEP_F10[v->step];

  bool old_rda_band = s_rda_band;
  bool old_hf = is_hf_active();

  if (dir > 0) {
    if (v->f10 + step > F10_MAX)
      v->f10 = F10_MIN;
    else
      v->f10 += step;
  } else {
    if (v->f10 < F10_MIN + step)
      v->f10 = F10_MAX - ((F10_MAX - F10_MIN) % step);
    else
      v->f10 -= step;
  }

  /* Переход в другой диапазон — подхватываем его шаг по умолчанию
   * (внутри диапазона шаг остаётся выбранным через V/M). */
  int8_t new_band = band_for_freq(v->f10);
  if (new_band >= 0 && new_band != old_band)
    v->step = BANDS[new_band].step;

  /* Лёгкая перестройка: полный radio_apply() нужен только при смене тракта
   * (BK/RDA/КВ). Фильтр переднего плана переключает сам RADIO_VfoTune и
   * только когда он реально меняется — без перезаписи AF/модуляции и
   * лишних щелчков. */
  bool new_rda_band = v->f10 >= RDA5807_F10_MIN &&
                      v->f10 <= RDA5807_F10_MAX && v->mod == RADIO_MOD_FM;
  bool new_hf = is_hf_active();
  if (new_rda_band != old_rda_band || new_hf != old_hf) {
    radio_apply();
    SAVE_MarkDirty();
    return;
  }
  if (new_hf) {
    apply_hf(v->f10);
    /* SetModulation(AM) снова открыл AF — возвращаем шумодавный gate. */
    s_af_valid[0] = false;
    squelch_update_af();
  } else if (new_rda_band) {
    s_rda_active = RDA5807_Play(v->f10, !v->sql_open);
    RADIO_RefreshAudio();
  } else {
    RADIO_VfoTune(gActiveVfo, v->f10);
  }
  SAVE_MarkDirty();
}

void RADIO_NextFilter(int8_t dir) {
  const uint8_t *list = gActiveVfo ? FILTERS_B : FILTERS_A;
  uint8_t n = gActiveVfo ? (uint8_t)ARRAY_SIZE(FILTERS_B)
                         : (uint8_t)ARRAY_SIZE(FILTERS_A);
  uint8_t idx = 0;

  for (uint8_t i = 0; i < n; i++) {
    if (list[i] == gVfo[gActiveVfo].filter) {
      idx = i;
      break;
    }
  }
  if (dir > 0)
    idx = (uint8_t)((idx + 1u) % n);
  else
    idx = (uint8_t)((idx + n - 1u) % n);

  gVfo[gActiveVfo].filter = list[idx];
  /* Kлючи RX0 влияют и на RX1 (общее питание RXV), поэтому обновляем оба. */
  radio_apply();
  SAVE_MarkDirty();
}

void RADIO_NextMod(void) {
  Vfo *v = &gVfo[gActiveVfo];
  v->mod = (uint8_t)((v->mod + 1u) % RADIO_MOD_COUNT);
  v->bw = (v->mod == RADIO_MOD_AM) ? BK4819_FILTER_BW_6k
                                   : BK4819_FILTER_BW_12k;
  radio_apply();
  SAVE_MarkDirty();
}

void RADIO_NextBandwidth(void) {
  Vfo *v = &gVfo[gActiveVfo];
  v->bw = (uint8_t)((v->bw + 1u) % 10u);
  radio_apply();
  SAVE_MarkDirty();
}

void RADIO_NextStepSize(void) {
  Vfo *v = &gVfo[gActiveVfo];
  v->step = (uint8_t)((v->step + 1u) % STEP_COUNT);
  SAVE_MarkDirty();
}

void RADIO_SetMod(uint8_t mod) {
  if (mod >= RADIO_MOD_COUNT)
    return;
  Vfo *v = &gVfo[gActiveVfo];
  v->mod = mod;
  v->bw = (mod == RADIO_MOD_AM) ? BK4819_FILTER_BW_6k
                                : BK4819_FILTER_BW_12k;
  radio_apply();
  SAVE_MarkDirty();
}

void RADIO_SetBandwidth(uint8_t bw) {
  if (bw >= 10u)
    return;
  gVfo[gActiveVfo].bw = bw;
  radio_apply();
  SAVE_MarkDirty();
}

void RADIO_SetStep(uint8_t step) {
  if (step >= STEP_COUNT)
    return;
  gVfo[gActiveVfo].step = step;
  SAVE_MarkDirty();
}

uint8_t RADIO_SquelchValue(void) { return gVfo[gActiveVfo].sql_value; }

void RADIO_SetSquelchValue(uint8_t v) {
  if (v > 11u)
    v = 11u;
  if (v == gVfo[gActiveVfo].sql_value)
    return;
  gVfo[gActiveVfo].sql_value = v;
  radio_apply();
  SAVE_MarkDirty();
}

uint8_t RADIO_GainIndex(void) { return gVfo[gActiveVfo].gain; }

void RADIO_SetGainIndex(uint8_t idx) {
  if (idx >= 32u)
    return;
  if (idx == gVfo[gActiveVfo].gain)
    return;
  gVfo[gActiveVfo].gain = idx;
  radio_apply();
  SAVE_MarkDirty();
}

void RADIO_NextReceiver(void) {
  gActiveVfo = (uint8_t)(1u - gActiveVfo);
  /* Смена активного VFO может включать/выключать КВ-режим. */
  radio_apply();
  SAVE_MarkDirty();
}

void RADIO_ToggleSquelch(uint8_t i) {
  if (i > 1u)
    return;
  /* SIDE1/SIDE2 — монитор: форс-открытие AF тракта (как gMonitorMode в
   * k1-fw), чтобы шумодав гарантированно открывался даже без сигнала. */
  s_monitor[i] = !s_monitor[i];
  radio_apply();
}

bool RADIO_TuneTo(uint32_t f10) {
  if (f10 > F10_MAX)
    return false;
  int8_t band = band_for_freq(f10);
  if (band < 0)
    return false;

  Vfo *v = &gVfo[gActiveVfo];
  v->f10 = f10;
  v->mod = BANDS[band].mod;
  v->bw = BANDS[band].bw;
  v->step = BANDS[band].step;
  radio_apply();
  SAVE_MarkDirty();
  return true;
}

void RADIO_ToggleRssiUpdates(void) {
  s_rssi_updates = !s_rssi_updates;
  SAVE_MarkDirty();
}

void RADIO_SetRssiUpdates(bool on) {
  s_rssi_updates = on;
  SAVE_MarkDirty();
}

bool RADIO_RssiUpdatesEnabled(void) { return s_rssi_updates; }

bool RADIO_MultiwatchOn(void) { return s_mw; }

void RADIO_SetMultiwatch(bool on) {
  if (s_mw == on)
    return;
  s_mw = on;
  radio_apply();
  SAVE_MarkDirty();
}

/* Панорама измеряет неактивным трактом при выключенном multiwatch: держим
 * его включённым, пока экран открыт. */
void RADIO_ForceReceiver(uint8_t i, bool on) {
  if (i > 1u)
    return;
  if (on)
    s_rx_force |= (uint8_t)(1u << i);
  else
    s_rx_force &= (uint8_t)~(1u << i);
}

/* Погашен ли тракт по REG_30 (0 = BK4819_Idle). */
bool RADIO_ReceiverOn(uint8_t i) { return i <= 1u && !s_bk_off[i]; }

uint16_t RADIO_ReceiverReg30(uint8_t i) {
  if (i > 1u)
    return 0;
  BK4819_SelectReceiver(i);
  uint16_t r = BK4819_ReadRegister(BK4819_REG_30);
  BK4819_SelectReceiver(gActiveVfo);
  return r;
}

uint16_t RADIO_ReceiverReg(uint8_t i, uint8_t reg) {
  if (i > 1u)
    return 0;
  BK4819_SelectReceiver(i);
  uint16_t r = BK4819_ReadRegister((BK4819_REGISTER_t)reg);
  BK4819_SelectReceiver(gActiveVfo);
  return r;
}

bool RADIO_PaOn(void) { return s_pa_on; }

void RADIO_Poll(void) {
  BK4819_SelectReceiver(0);
  if (rx_required(0)) {
    s_rssi_raw[0] = BK4819_GetRSSI();
    s_noise_raw[0] = BK4819_GetNoise();
    s_glitch_raw[0] = BK4819_GetGlitch();
    s_sql_rx[0] = BK4819_IsSquelchOpen();
  } else {
    /* Погашенный (REG_30=0) чип ничего осмысленного не отдаёт. */
    s_rssi_raw[0] = 0;
    s_noise_raw[0] = 0;
    s_glitch_raw[0] = 0;
    s_sql_rx[0] = false;
  }
  if (s_hf_active) {
    /* RX1 в КВ-режиме передаёт (LO), своих RSSI/noise/glitch/шумодава нет. */
    s_rssi_raw[1] = s_rssi_raw[0];
    s_noise_raw[1] = s_noise_raw[0];
    s_glitch_raw[1] = s_glitch_raw[0];
    s_sql_rx[1] = s_sql_rx[0];
  } else if (rx_required(1)) {
    BK4819_SelectReceiver(1);
    s_rssi_raw[1] = BK4819_GetRSSI();
    s_noise_raw[1] = BK4819_GetNoise();
    s_glitch_raw[1] = BK4819_GetGlitch();
    s_sql_rx[1] = BK4819_IsSquelchOpen();
  } else {
    s_rssi_raw[1] = 0;
    s_noise_raw[1] = 0;
    s_glitch_raw[1] = 0;
    s_sql_rx[1] = false;
  }
  if (s_rda_active) {
    uint16_t r = RDA5807_Rssi();
    if (r != 0xFFFFu) {
      s_rssi_raw[gActiveVfo] = (uint16_t)(r * 2u);
      s_noise_raw[gActiveVfo] = 0;
      s_glitch_raw[gActiveVfo] = 0;
    }
  }
  BK4819_SelectReceiver(gActiveVfo);
  /* Открытие AF по свежему флагу шумодава (k1-fw-логика). */
  squelch_update_af();
  bool sq_open = RADIO_SquelchOpen(gActiveVfo);
  RXLED_Set(sq_open);
  BL_OnSquelch(sq_open);
  RADIO_RefreshAudio();
}

/* --- Сканер: быстрые операции с отдельным трактом ----------------------- */

void RADIO_VfoAutoFilter(uint8_t vfo, uint32_t f10) {
  if (vfo > 1u)
    return;
  RADIO_VfoSetFilter(vfo, RADIO_ScanFilter(vfo, f10));
}

void RADIO_VfoTune(uint8_t vfo, uint32_t f10) {
  if (vfo > 1u)
    return;
  gVfo[vfo].f10 = f10;
  /* Автофильтр переднего плана — здесь, на самой глубокой перестройке:
   * сканер/анализатор/панорама больше не считают его сами. Запись REG_33
   * внутри RADIO_VfoSetFilter происходит только при смене фильтра. */
  RADIO_VfoAutoFilter(vfo, f10);
  BK4819_SelectReceiver(vfo);
  /* BK4819 требует импульс VCO-калибровки (REG_30) на КАЖДОЙ перестройке:
   * после SetFrequency без него PLL остаётся на старой калибровке и тракт
   * глохнет уже при уходе на 0.2 МГц (проверено на 432→432.2: RSSI 95
   * вместо 193, даже через 0.5 с). Раньше здесь был только SetFrequency
   * ради скорости — из-за этого УВЧ-скан не видел сигналы. */
  BK4819_TuneTo(f10, false);
}

void RADIO_VfoSetAudio(uint8_t vfo, bool on) {
  if (vfo > 1u)
    return;
  gVfo[vfo].sql_open = on;
  if (on)
    audio_gate_open(vfo, BK4819_AF_FM);
  else
    audio_gate_close(vfo);
}

void RADIO_VfoSetFilter(uint8_t vfo, uint8_t filter) {
  if (vfo > 1u || filter >= RF_COUNT || gVfo[vfo].filter == filter)
    return;
  gVfo[vfo].filter = filter;
  /* REG_33 общий для обоих чипов (питание RXV и PIN-диоды): переписываем оба,
   * а затем возвращаемся на нужный тракт. Частоты не трогаем. */
  apply_frontend();
  BK4819_SelectReceiver(vfo);
}

uint16_t RADIO_VfoRssi(uint8_t vfo) {
  if (vfo > 1u)
    return 0;
  BK4819_SelectReceiver(vfo);
  s_rssi_raw[vfo] = BK4819_GetRSSI();
  return s_rssi_raw[vfo];
}

void RADIO_VfoMeasure(uint8_t vfo, uint16_t *rssi, uint8_t *noise,
                      uint8_t *glitch) {
  if (vfo > 1u) {
    if (rssi)
      *rssi = 0;
    if (noise)
      *noise = 0;
    if (glitch)
      *glitch = 0;
    return;
  }
  BK4819_SelectReceiver(vfo);
  s_rssi_raw[vfo] = BK4819_GetRSSI();
  if (rssi)
    *rssi = s_rssi_raw[vfo];
  if (noise)
    *noise = BK4819_GetNoise();
  if (glitch)
    *glitch = BK4819_GetGlitch();
}

void RADIO_ScanPrepare(void) {
  /* Сканеру нужны два независимых BK-тракта: RDA5807 гасим (в т.ч. если он
   * остался включён прямым тестом из консоли). */
  RDA5807_Sleep();
  s_rda_active = false;
  s_rda_band = false;
  /* Из КВ-режима RX1 мог остаться в TX (гетеродин). Сканеру нужны два
   * независимых приёмника, поэтому принудительно возвращаем RX1 в RX. */
  if (s_hf_active) {
    BK4819_SelectReceiver(1);
    BK4819_WriteRegister(BK4819_REG_36, 0x0000);
    BK4819_RX_TurnOn();
    s_hf_active = false;
  }
  for (uint8_t i = 0; i < 2u; i++) {
    BK4819_SelectReceiver(i);
    /* Активный BK мог быть погашен в FM-вещании — вернуть в RX. */
    if (s_bk_off[i]) {
      BK4819_RX_TurnOn();
      s_bk_off[i] = false;
    }
    BK4819_SetModulation(MOD_FM);
    BK4819_SetFilterBandwidth(BK4819_FILTER_BW_7k);
    BK4819_SetAGC(true, AUTO_GAIN_INDEX);
    audio_gate_close(i);
  }
  BK4819_SelectReceiver(0);
  /* Оба тракта разбужены — теперь фронтенд можно включать полностью. */
  apply_frontend();
  RADIO_RefreshAudio();
}

void RADIO_ApplyBand(uint32_t f10, uint8_t step_idx) {
  if (f10 > F10_MAX)
    return;
  int8_t b = band_for_freq(f10);
  Vfo *v = &gVfo[gActiveVfo];
  v->f10 = f10;
  v->step = step_idx < STEP_COUNT ? step_idx : BANDS[b >= 0 ? b : 0].step;
  v->mod = b >= 0 ? BANDS[b].mod : RADIO_MOD_FM;
  v->bw = b >= 0 ? BANDS[b].bw : BK4819_FILTER_BW_12k;
  v->sql_open = true;
  radio_apply();
}

uint8_t RADIO_ScanFilter(uint8_t vfo, uint32_t f10) {
  /* Автофильтр по частоте для каждого тракта.
   * RX0 умеет только 150/430, причём F430 (широкий ФНЧ) на этой плате
   * выигрывает у узкого F150 почти везде: F150 без калибровки варикапов
   * даёт провал на 145 и режет 18..118. Поэтому RX0 — всегда F430
   * (для КВ <18 МГц биты REG_33 всё равно задаёт apply_hf()). */
  if (vfo == 0u)
    return RF_430;

  /* RX1 (BK4819N) — полный набор. Границы сняты генератором tinySA
   * (FM, -75 дБм на входе, RSSI после VCO-калибровки): 600 лучше всего
   * держит 32..255, 50 — 255..590, 600 — 590..760, 800 — 760..900,
   * 50 — 900..1150, 800 — 1150..1300. */
  if (f10 < 1800u * KHZ)
    return RF_SW_MW;
  if (f10 < 32u * MHZ)
    return RF_30;
  if (f10 < 255u * MHZ)
    return RF_600;
  if (f10 < 590u * MHZ)
    return RF_50;
  if (f10 < 760u * MHZ)
    return RF_600;
  if (f10 < 900u * MHZ)
    return RF_800;
  if (f10 < 1150u * MHZ)
    return RF_50;
  return RF_800;
}

uint16_t RADIO_RssiRawAt(uint8_t i) { return i <= 1u ? s_rssi_raw[i] : 0; }

uint8_t RADIO_NoiseAt(uint8_t i) { return i <= 1u ? s_noise_raw[i] : 0; }

uint8_t RADIO_GlitchAt(uint8_t i) { return i <= 1u ? s_glitch_raw[i] : 0; }

int16_t RADIO_RssiDbmAt(uint8_t i) { return Rssi2DBm(s_rssi_raw[i]); }

uint32_t RADIO_Freq(void) { return gVfo[gActiveVfo].f10; }

uint32_t RADIO_StepF10(void) {
  return STEP_F10[gVfo[gActiveVfo].step];
}

uint32_t RADIO_StepF10At(uint8_t step) {
  return step < STEP_COUNT ? STEP_F10[step] : 0;
}

uint8_t RADIO_StepCount(void) { return STEP_COUNT; }

const char *RADIO_BandName(void) {
  int8_t b = band_for_freq(gVfo[gActiveVfo].f10);
  return b < 0 ? "---" : BANDS[b].name;
}



const char *RADIO_ModName(uint8_t mod) {
  return mod < RADIO_MOD_COUNT ? MOD_NAMES[mod] : "?";
}

const char *RADIO_BandwidthName(uint8_t bw) {
  return bw < 10u ? BW_NAMES[bw] : "?";
}

const char *RADIO_StepName(uint8_t step) {
  return step < STEP_COUNT ? STEP_NAMES[step] : "?";
}

const char *RADIO_FilterName(uint8_t filter) {
  return filter < RF_COUNT ? FILTER_NAMES[filter] : "?";
}

bool RADIO_SquelchOpen(uint8_t i) {
  return i <= 1u ? (s_monitor[i] || s_sql_rx[i]) : false;
}

bool RADIO_IsRda(void) { return s_rda_active; }

bool RADIO_HfActive(void) { return s_hf_active; }
