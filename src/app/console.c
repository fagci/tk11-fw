#include "console.h"

#include "../driver/debug.h"
#include "../driver/battery.h"
#include "../driver/bk4819.h"
#include "../driver/keyboard.h"
#include "../driver/power.h"
#include "../driver/rda5807.h"
#include "../driver/st7565.h"
#include "../driver/systick.h"
#include "../ui/graphics.h"
#include "gpio.h"
#include "analyser.h"
#include "fc.h"
#include "backlight.h"
#include "clk.h"
#include "hfscan.h"
#include "loot.h"
#include "irqs.h"
#include "misc.h"
#include "panorama.h"
#include "radio.h"
#include "save.h"
#include "scan.h"
#include "settings.h"
#include "test.h"
#include "vfo.h"
#include "vfomenu.h"

/* Бутлоадер входит в режим обновления, когда на старте видит зажатый PTT.
 * Программно эмулируем: прижимаем PTT-выводы (B24 — узел делителя, A24 —
 * бывший вход RX) к земле, GPIO с POR-сбросом, затем NVIC_SystemReset. */

#define LINE_MAX 40u

static char s_line[LINE_MAX];
static uint8_t s_len;
static bool s_ready;

static bool eq(const char *a, const char *b) {
  while (*a && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}

static char *next_tok(char **p) {
  char *s = *p;
  while (*s == ' ')
    s++;
  if (!*s)
    return NULL;
  char *e = s;
  while (*e && *e != ' ')
    e++;
  if (*e) {
    *e = 0;
    e++;
  }
  *p = e;
  return s;
}

static uint32_t parse_u32(const char *s) {
  uint32_t v = 0;
  if (!s)
    return 0;
  while (*s >= '0' && *s <= '9') {
    v = v * 10u + (uint32_t)(*s - '0');
    if (v > 100000000u)
      return 100000000u;
    s++;
  }
  return v;
}

static uint32_t parse_hex32(const char *s) {
  uint32_t v = 0;
  if (!s)
    return 0;
  for (;; s++) {
    char c = *s;
    uint8_t d;
    if (c >= '0' && c <= '9')
      d = (uint8_t)(c - '0');
    else if (c >= 'a' && c <= 'f')
      d = (uint8_t)(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F')
      d = (uint8_t)(c - 'A' + 10);
    else
      break;
    v = (v << 4) | d;
  }
  return v;
}

/* "433.5" (МГц) → единицы 10 Гц. */
static uint32_t parse_f10(const char *s) {
  uint32_t ip = 0, fr = 0;
  uint8_t fd = 0;
  bool dot = false;
  if (!s)
    return 0;
  while (*s) {
    char c = *s++;
    if (c == '.') {
      dot = true;
      continue;
    }
    if (c < '0' || c > '9')
      continue;
    if (dot) {
      if (fd < 5u) {
        fr = fr * 10u + (uint32_t)(c - '0');
        fd++;
      }
    } else {
      ip = ip * 10u + (uint32_t)(c - '0');
    }
  }
  while (fd < 5u) {
    fr *= 10u;
    fd++;
  }
  return ip * MHZ + fr;
}

static uint8_t parse_vfo(const char *s) {
  return (s && (s[0] == 'b' || s[0] == 'B')) ? 1u : 0u;
}

/* -1 — авто по частоте, -2 — неизвестно. */
static int8_t parse_filter(const char *s) {
  if (!s)
    return -2;
  if (eq(s, "auto") || eq(s, "a"))
    return -1;
  if (eq(s, "mw") || eq(s, "sw"))
    return (int8_t)RF_SW_MW;
  for (int8_t i = 0; i < (int8_t)RF_COUNT; i++) {
    if (eq(s, RADIO_FilterName((uint8_t)i)))
      return i;
  }
  return -2;
}

static void help(void) {
  debug_println("? t m ta tb k v md f s d c g n r scan an fc rda hf");
  debug_println("s lo hi stepkHz | d us | c ms | g n | gl max | w need");
  debug_println("bands loot | menu radio | r rpt | shot | flash | reset");
  debug_println("flinfo fltest cfg save | bl [m|n|t|q val] | mw [on|off] | mon a|b");
  debug_println("pwr - REG_30 обоих BK (0 = тракт погашен)");
  debug_println("bat [cal mV] - батарея B25 (мВ/вольты/проценты)");
  debug_println("hfl | hfn <margin> | hfa <min> | hfd <ms> | hfp <MHz> | hfk l|r | snr");
}

/* Дамп последнего отрисованного кадра (без повторной отрисовки): 64 строки
 * по 128 символов. Показывает именно то, что уйдёт/ушло в LCD. */
static void screen_dump(void) {
  static char row[LCD_WIDTH + 1];
  debug_print("[scr] BEGIN t=");
  debug_u32(systick_ms());
  debug_println("");
  for (uint8_t y = 0; y < LCD_HEIGHT; y++) {
    uint8_t page = (uint8_t)(y >> 3);
    uint8_t bit = (uint8_t)(1u << (y & 7));
    for (uint8_t x = 0; x < LCD_WIDTH; x++)
      row[x] = (gFrameBuffer[page][x] & bit) ? '#' : '.';
    row[LCD_WIDTH] = 0;
    debug_println(row);
  }
  debug_println("[scr] END");
}

static void pin_low(uint8_t ie, uint8_t oe, uint8_t outds, uint8_t out,
                    uint32_t mask) {
  GpioClrRegBits(ie, mask);
  GpioSetRegBits(oe, mask);
  GpioClrRegBits(outds, mask);
  GpioClrRegBits(out, mask);
}

static void flash_mode(void) {
  debug_println("[fl] hold PTT low, reset");
  /* GPIO сбрасывается только по POR — тогда прижатые выводы переживут
   * NVIC_SystemReset, и бутлоадер увидит «зажатую PTT». */
  GpioPorSysReset(GPIO_RSTSRC_PORREST);
  pin_low(GPIO_A_IE, GPIO_A_OE, GPIO_A_OUTDS, GPIO_A_OUT, GPIOA24);
  pin_low(GPIO_B_IE, GPIO_B_OE, GPIO_B_OUTDS, GPIO_B_OUT, GPIOB24);
  delay_ms(20);
  NVIC_SystemReset();
}

static void t_setup(bool need_measure) {
  if (!TEST_Active()) {
    if (LOOT_IsActive()) {
      debug_println("[!] exit loot first");
      return;
    }
    if (SCAN_IsActive())
      SCAN_Stop();
    if (HFSCAN_IsActive())
      HFSCAN_Stop();
    if (!TEST_Enter())
      return;
  }
  if (need_measure) {
    TEST_Measure(0, true);
    TEST_Measure(1, true);
  }
}

static void exec(char *line) {
  char *p = line;
  char *c = next_tok(&p);
  if (!c)
    return;

  if (eq(c, "?") || eq(c, "help")) {
    help();
  } else if (eq(c, "flinfo")) {
    SAVE_Info();
  } else if (eq(c, "fltest")) {
    SAVE_Test();
  } else if (eq(c, "cfg")) {
    SAVE_Print();
  } else if (eq(c, "save")) {
    if (HFSCAN_IsActive())
      HFSCAN_Stop();
    SAVE_Now();
  } else if (eq(c, "mw")) {
    char *a = next_tok(&p);
    if (!a) {
      debug_println(RADIO_MultiwatchOn() ? "[mw] on" : "[mw] off");
    } else {
      RADIO_SetMultiwatch(eq(a, "on") || eq(a, "1"));
      debug_println(RADIO_MultiwatchOn() ? "[mw] on" : "[mw] off");
    }
  } else if (eq(c, "pwr")) {
    debug_hex(RADIO_ReceiverOn(0) ? "[pwr] A ON" : "[pwr] A OFF",
              RADIO_ReceiverReg30(0));
    debug_hex(RADIO_ReceiverOn(1) ? "[pwr] B ON" : "[pwr] B OFF",
              RADIO_ReceiverReg30(1));
    debug_hex("[pwr] A r33", RADIO_ReceiverReg(0, 0x33));
    debug_hex("[pwr] B r33", RADIO_ReceiverReg(1, 0x33));
    debug_hex("[pwr] A r37", RADIO_ReceiverReg(0, 0x37));
    debug_hex("[pwr] B r37", RADIO_ReceiverReg(1, 0x37));
    debug_println(RADIO_PaOn() ? "[pwr] pa on" : "[pwr] pa off");
  } else if (eq(c, "keys")) {
    debug_print("[keys] busy=");
    debug_u32(keyboard_matrix_busy());
    debug_print(" wake=");
    debug_u32(keyboard_take_wake());
    debug_print(" in=");
    debug_hex("", GpioGetReg(GPIO_B_IN) &
                     (GPIOB20 | GPIOB21 | GPIOB22 | GPIOB26));
    debug_print(" ptt=");
    debug_u32(keyboard_ptt_raw());
  } else if (eq(c, "clk")) {
    char *a = next_tok(&p);
    if (eq(a, "rc")) {
      bool ok = POWER_DpllOff();
      debug_println(ok ? "[clk] rc 48M, dpll closed" : "[clk] dpll switch failed");
    } else {
      debug_hex("[clk] div", ClkModuleDivGet());
      debug_hex("[clk] mode", ClkCurrentClkModeGet());
      debug_hex("[clk] hz", ClkGetCurrentSysClkFreq());
      debug_hex("[clk] sel", ClkModuleClkSelGet());
      debug_hex("[clk] fshc", ClkFshcClkSelGet());
    }
  } else if (eq(c, "mon")) {
    char *a = next_tok(&p);
    if (!a) {
      debug_println("[!] mon a|b");
    } else {
      uint8_t i = (eq(a, "b") || eq(a, "1")) ? 1u : 0u;
      RADIO_ToggleSquelch(i);
      debug_println(RADIO_SquelchOpen(i) ? "[mon] open" : "[mon] closed");
      UI_RequestRedraw();
    }
  } else if (eq(c, "bl")) {
    char *m = next_tok(&p);
    if (!m) {
      BL_Print();
    } else if (eq(m, "m")) {
      BL_SetMax((uint8_t)parse_u32(next_tok(&p)));
      SAVE_MarkDirty();
      BL_Activity();
    } else if (eq(m, "n")) {
      BL_SetMin((uint8_t)parse_u32(next_tok(&p)));
      SAVE_MarkDirty();
      BL_TurnOff();
    } else if (eq(m, "t")) {
      BL_SetTime((uint8_t)parse_u32(next_tok(&p)));
      SAVE_MarkDirty();
      BL_Activity();
    } else if (eq(m, "q")) {
      BL_SetSqlMode((uint8_t)parse_u32(next_tok(&p)));
      SAVE_MarkDirty();
    } else {
      debug_println("[!] bl m|n|t|q <val>");
    }
  } else if (eq(c, "bat")) {
    char *a = next_tok(&p);
    if (!a) {
      BATTERY_Update();
      debug_print("[bat] pin=");
      debug_u32(BATTERY_RawMv());
      debug_print("mV V=");
      debug_u32(gBatteryVoltage / 100);
      debug_putc('.');
      if (gBatteryVoltage % 100 < 10)
        debug_putc('0');
      debug_u32(gBatteryVoltage % 100);
      debug_print(" pct=");
      debug_u32(gBatteryPercent);
      debug_print(" cal=");
      debug_u32(BATTERY_Calibration());
      debug_println("");
    } else if (eq(a, "cal")) {
      uint32_t mv = parse_u32(next_tok(&p));
      BATTERY_Calibrate(mv);
      debug_print("[bat] cal=");
      debug_u32(BATTERY_Calibration());
      debug_print(" V=");
      debug_u32(gBatteryVoltage / 100);
      debug_putc('.');
      if (gBatteryVoltage % 100 < 10)
        debug_putc('0');
      debug_u32(gBatteryVoltage % 100);
      debug_println("V");
      UI_RequestRedraw();
    } else {
      debug_println("[!] bat | bat cal <mV>");
    }
  } else if (eq(c, "t")) {
    if (TEST_Active())
      TEST_Exit();
    else
      t_setup(false);
    UI_RequestRedraw();
  } else if (eq(c, "m")) {
    t_setup(true);
  } else if (eq(c, "k")) {
    char *a = next_tok(&p);
    if (!TEST_Active())
      t_setup(false);
    if (TEST_Active())
      TEST_RetuneCal(parse_vfo(a));
  } else if (eq(c, "v")) {
    char *a = next_tok(&p);
    uint32_t f = parse_f10(a);
    if (!a) {
      debug_println("[!] v <MHz>");
      return;
    }
    if (TEST_Active())
      TEST_Exit();
    if (!RADIO_TuneTo(f)) {
      debug_println("[!] freq out of range");
      return;
    }
    RADIO_Poll();
    for (uint8_t i = 0; i < 2u; i++) {
      debug_putc(i ? 'B' : 'A');
      debug_putc(' ');
      debug_f10(gVfo[i].f10);
      debug_print(" r=");
      debug_u32(RADIO_RssiRawAt(i));
      debug_print(" n=");
      debug_u32(RADIO_NoiseAt(i));
      debug_print(" g=");
      debug_u32(RADIO_GlitchAt(i));
      debug_print(" s=");
      debug_print(RADIO_StepName(gVfo[i].step));
      debug_println("");
    }
    debug_print("band=");
    debug_println(RADIO_BandName());
  } else if (eq(c, "md")) {
    char *a = next_tok(&p);
    uint8_t m = RADIO_MOD_FM;
    if (eq(a, "am"))
      m = RADIO_MOD_AM;
    else if (eq(a, "usb"))
      m = RADIO_MOD_USB;
    else if (eq(a, "lsb"))
      m = RADIO_MOD_LSB;
    else if (!eq(a, "fm")) {
      debug_println("[!] md am|fm|usb|lsb");
      return;
    }
    if (TEST_Active())
      TEST_Exit();
    gVfo[gActiveVfo].mod = m;
    RADIO_Apply();
    SAVE_MarkDirty();
    debug_print("[md] ");
    debug_println(RADIO_ModName(m));
  } else if (eq(c, "ta") || eq(c, "tb")) {
    char *a = next_tok(&p);
    if (!a) {
      debug_println("[!] ta <MHz>");
      return;
    }
    uint8_t v = c[1] == 'b' ? 1u : 0u;
    if (!TEST_Active())
      t_setup(false);
    if (!TEST_Active())
      return;
    TEST_Tune(v, parse_f10(a));
    TEST_Measure(v, true);
  } else if (eq(c, "f")) {
    char *a = next_tok(&p);
    char *n = next_tok(&p);
    int8_t flt = parse_filter(n);
    if (flt == -2) {
      debug_println("[!] f a auto|mw|30|50|150|430|600|800");
      return;
    }
    if (!TEST_Active())
      t_setup(false);
    if (TEST_Active())
      TEST_SetFilter(parse_vfo(a), flt);
  } else if (eq(c, "s")) {
    char *a = next_tok(&p);
    char *b = next_tok(&p);
    char *d = next_tok(&p);
    uint32_t lo = parse_f10(a), hi = parse_f10(b);
    if (!lo || !hi) {
      debug_println("[!] s lo hi stepkHz");
      return;
    }
    TEST_Sweep(lo, hi, parse_u32(d));
  } else if (eq(c, "d")) {
    uint32_t us = parse_u32(next_tok(&p));
    SCAN_SetDwell(us);
    TEST_SetDwell(SCAN_Dwell());
    debug_print("[t] dwell ");
    debug_u32(SCAN_Dwell());
    debug_println(" us");
  } else if (eq(c, "c")) {
    uint32_t ms = parse_u32(next_tok(&p));
    SCAN_SetConfirm(ms);
    debug_print("[t] confirm ");
    debug_u32(SCAN_Confirm());
    debug_println(" ms");
  } else if (eq(c, "g")) {
    TEST_SetMargin((uint16_t)parse_u32(next_tok(&p)));
    SCAN_SetMargin(TEST_Margin());
    debug_print("[t] margin ");
    debug_u32(TEST_Margin());
    debug_println("");
  } else if (eq(c, "n")) {
    SCAN_SetNoiseMargin((uint8_t)parse_u32(next_tok(&p)));
    debug_print("[t] noise margin ");
    debug_u32(SCAN_NoiseMargin());
    debug_println("");
  } else if (eq(c, "gl")) {
    SCAN_SetGlitchMax((uint8_t)parse_u32(next_tok(&p)));
    debug_print("[t] glitch max ");
    debug_u32(SCAN_GlitchMax());
    debug_println("");
  } else if (eq(c, "w")) {
    SCAN_SetConfirmNeed((uint8_t)parse_u32(next_tok(&p)));
    debug_print("[t] confirm need ");
    debug_u32(SCAN_ConfirmNeed());
    debug_println("");
  } else if (eq(c, "an")) {
    if (TEST_Active())
      TEST_Exit();
    if (SCAN_IsActive())
      SCAN_Stop();
    if (HFSCAN_IsActive())
      HFSCAN_Stop();
    if (ANALYSER_IsActive())
      ANALYSER_Stop();
    else
      ANALYSER_Start();
    debug_println(ANALYSER_IsActive() ? "[an] on" : "[an] off");
    UI_RequestRedraw();
  } else if (eq(c, "hf") || eq(c, "hfscan")) {
    if (HFSCAN_IsActive()) {
      HFSCAN_Stop();
    } else {
      if (TEST_Active())
        TEST_Exit();
      if (SCAN_IsActive())
        SCAN_Stop();
      if (FC_IsActive())
        FC_Stop();
      if (ANALYSER_IsActive())
        ANALYSER_Stop();
      if (LOOT_IsActive())
        LOOT_HandleKey(KEY_EXIT, KEY_EVENT_RELEASE);
      HFSCAN_Start();
    }
    debug_println(HFSCAN_IsActive() ? "[hf] on" : "[hf] off");
    UI_RequestRedraw();
  } else if (eq(c, "hfs")) {
    HFSCAN_PrintState();
  } else if (eq(c, "hfl")) {
    HFSCAN_PrintMarks();
  } else if (eq(c, "hfn")) {
    HFSCAN_SetSnrMargin((uint8_t)parse_u32(next_tok(&p)));
    debug_print("[hf] snr margin ");
    debug_u32(HFSCAN_SnrMargin());
    debug_println("");
  } else if (eq(c, "hfa")) {
    HFSCAN_SetSnrMin((uint8_t)parse_u32(next_tok(&p)));
    debug_print("[hf] snr min ");
    debug_u32(HFSCAN_SnrMin());
    debug_println("");
  } else if (eq(c, "hfd")) {
    HFSCAN_SetSettle((uint16_t)parse_u32(next_tok(&p)));
    debug_print("[hf] settle ");
    debug_u32(HFSCAN_Settle());
    debug_println(" ms");
  } else if (eq(c, "hfp")) {
    uint32_t f = parse_f10(next_tok(&p));
    if (!f) {
      debug_println("[!] hfp <MHz>");
      return;
    }
    HFSCAN_Probe(f);
  } else if (eq(c, "hfk")) {
    char *a = next_tok(&p);
    KEY_Code_t k;
    if (eq(a, "l") || eq(a, "left"))
      k = KEY_LEFT;
    else if (eq(a, "r") || eq(a, "right"))
      k = KEY_RIGHT;
    else {
      debug_println("[!] hfk l|r");
      return;
    }
    HFSCAN_HandleKey(k, KEY_EVENT_PRESS);
    HFSCAN_HandleKey(k, KEY_EVENT_RELEASE);
  } else if (eq(c, "snr")) {
    for (uint8_t i = 0; i < 2u; i++) {
      BK4819_SelectReceiver(i);
      debug_print(i == 0u ? "A snr=" : "B snr=");
      debug_u32(BK4819_GetSNR());
      debug_print(" r=");
      debug_u32(BK4819_GetRSSI());
      debug_print(" n=");
      debug_u32(BK4819_GetNoise());
      debug_print(" g=");
      debug_u32(BK4819_GetGlitch());
      debug_println("");
    }
    BK4819_SelectReceiver(gActiveVfo);
  } else if (eq(c, "scan")) {
    if (TEST_Active())
      TEST_Exit();
    if (HFSCAN_IsActive())
      HFSCAN_Stop();
    if (SCAN_IsActive())
      SCAN_Stop();
    else
      SCAN_Start();
    debug_println(SCAN_IsActive() ? "[scan] on" : "[scan] off");
    UI_RequestRedraw();
  } else if (eq(c, "p")) {
    SCAN_PrintState();
  } else if (eq(c, "fc")) {
    char *a = next_tok(&p);
    if (HFSCAN_IsActive())
      HFSCAN_Stop();
    if (eq(a, "off"))
      FC_Stop();
    else if (FC_IsActive())
      FC_PrintState();
    else
      FC_Start();
    debug_println(FC_IsActive() ? "[fc] on" : "[fc] off");
    UI_RequestRedraw();
  } else if (eq(c, "fcm")) {
    if (!FC_IsActive())
      FC_Start();
    FC_SetMode((uint8_t)parse_u32(next_tok(&p)));
  } else if (eq(c, "fclo")) {
    if (!FC_IsActive())
      FC_Start();
    FC_SetLo(parse_f10(next_tok(&p)));
  } else if (eq(c, "fcf")) {
    if (!FC_IsActive())
      FC_Start();
    FC_SetFilter((uint8_t)parse_u32(next_tok(&p)));
  } else if (eq(c, "fch")) {
    if (!FC_IsActive())
      FC_Start();
    FC_SetHz((uint16_t)parse_u32(next_tok(&p)));
  } else if (eq(c, "rda")) {
    char *a = next_tok(&p);
    if (!a) {
      uint16_t r2 = 0, r3 = 0, r4 = 0, r7 = 0, ra, rb;
      RDA5807_ReadReg(0x02u, &r2);
      RDA5807_ReadReg(0x03u, &r3);
      RDA5807_ReadReg(0x04u, &r4);
      RDA5807_ReadReg(0x07u, &r7);
      if (RDA5807_ReadStatus(&ra, &rb)) {
        debug_print("rda r2=");
        debug_u32(r2);
        debug_print(" r3=");
        debug_u32(r3);
        debug_print(" r4=");
        debug_u32(r4);
        debug_print(" r7=");
        debug_u32(r7);
        debug_print(" a=");
        debug_u32(ra);
        debug_print(" b=");
        debug_u32(rb);
        debug_println("");
      } else {
        debug_println("[rda] no answer");
      }
    } else if (eq(a, "off")) {
      RDA5807_Sleep();
      RADIO_RefreshAudio();
      debug_println("[rda] off");
    } else {
      uint32_t f = parse_f10(a);
      if (f < RDA5807_F10_MIN || f > RDA5807_F10_MAX) {
        debug_println("[!] rda 87..108 MHz");
      } else {
        debug_println(RDA5807_Play(f, false) ? "[rda] ok" : "[rda] no answer");
        RADIO_RefreshAudio();
      }
    }
  } else if (eq(c, "rdaw")) {
    /* rdaw <reg> <hex16> — прямая запись регистра RDA (отладка softmute/blend). */
    uint32_t reg = parse_hex32(next_tok(&p));
    uint32_t val = parse_hex32(next_tok(&p));
    bool ok = RDA5807_WriteReg((uint8_t)reg, (uint16_t)val);
    debug_print("[rdaw] ");
    debug_print(ok ? "ok" : "no answer");
    debug_println("");
  } else if (eq(c, "shot")) {
    screen_dump();
  } else if (eq(c, "esc")) {
    if (SETTINGS_Active())
      SETTINGS_Close();
    else if (VFOMENU_Active())
      VFOMENU_Close();
    else if (TEST_Active())
      TEST_Exit();
    else if (LOOT_IsActive())
      LOOT_HandleKey(KEY_EXIT, KEY_EVENT_RELEASE);
    else if (FC_IsActive())
      FC_Stop();
    else if (ANALYSER_IsActive())
      ANALYSER_Stop();
    else if (HFSCAN_IsActive())
      HFSCAN_Stop();
    else if (SCAN_UiActive())
      SCAN_HandleKey(KEY_EXIT, KEY_EVENT_RELEASE);
    UI_RequestRedraw();
  } else if (eq(c, "menu") || eq(c, "settings")) {
    if (TEST_Active())
      TEST_Exit();
    if (FC_IsActive())
      FC_Stop();
    if (LOOT_IsActive())
      LOOT_HandleKey(KEY_EXIT, KEY_EVENT_RELEASE);
    if (SCAN_UiActive())
      SCAN_HandleKey(KEY_EXIT, KEY_EVENT_RELEASE);
    if (HFSCAN_IsActive())
      HFSCAN_Stop();
    PANORAMA_Stop();
    VFOMENU_Close();
    SETTINGS_Open();
    UI_RequestRedraw();
  } else if (eq(c, "radio")) {
    if (TEST_Active())
      TEST_Exit();
    if (FC_IsActive())
      FC_Stop();
    if (LOOT_IsActive())
      LOOT_HandleKey(KEY_EXIT, KEY_EVENT_RELEASE);
    if (SCAN_UiActive())
      SCAN_HandleKey(KEY_EXIT, KEY_EVENT_RELEASE);
    if (HFSCAN_IsActive())
      HFSCAN_Stop();
    PANORAMA_Stop();
    SETTINGS_Close();
    VFOMENU_Open();
    UI_RequestRedraw();
  } else if (eq(c, "bands")) {
    if (TEST_Active())
      TEST_Exit();
    if (FC_IsActive())
      FC_Stop();
    if (LOOT_IsActive())
      LOOT_HandleKey(KEY_EXIT, KEY_EVENT_RELEASE);
    if (HFSCAN_IsActive())
      HFSCAN_Stop();
    SCAN_OpenSelector();
    UI_RequestRedraw();
  } else if (eq(c, "loot")) {
    if (TEST_Active())
      TEST_Exit();
    if (FC_IsActive())
      FC_Stop();
    if (SCAN_UiActive())
      SCAN_HandleKey(KEY_EXIT, KEY_EVENT_RELEASE);
    if (HFSCAN_IsActive())
      HFSCAN_Stop();
    LOOT_Open();
    UI_RequestRedraw();
  } else if (eq(c, "r")) {
    TEST_SetReport(!TEST_Report());
  } else if (eq(c, "flash")) {
    flash_mode();
  } else if (eq(c, "reset")) {
    debug_println("[cmd] reset");
    delay_ms(10);
    NVIC_SystemReset();
  } else {
    debug_println("[!] ? help");
  }
}

void CONSOLE_Init(void) {
  debug_rx_init();
  s_len = 0;
  s_ready = true;
  debug_println("[cmd] ready, '?' help");
}

void CONSOLE_Poll(void) {
  if (!s_ready)
    return;
  for (uint8_t i = 0; i < 16u; i++) {
    int ch = debug_getc();
    if (ch < 0)
      break;
    if (ch == '\r' || ch == '\n') {
      if (s_len) {
        s_line[s_len] = 0;
        s_len = 0;
        exec(s_line);
      }
      continue;
    }
    if (ch == 8 || ch == 127) {
      if (s_len)
        s_len--;
      continue;
    }
    if (s_len < LINE_MAX - 1u)
      s_line[s_len++] = (char)ch;
  }
}
