#include "console.h"

#include "../driver/debug.h"
#include "../driver/rda5807.h"
#include "../driver/systick.h"
#include "gpio.h"
#include "loot.h"
#include "irqs.h"
#include "misc.h"
#include "radio.h"
#include "scan.h"
#include "test.h"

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
  debug_println("? t m ta tb k v md f s d c g n r");
  debug_println("ta 433.5 / tb 145.5 tune");
  debug_println("s lo hi stepkHz  sweep");
  debug_println("d us c ms g n  tune scan");
  debug_println("gl max w need  confirm limits");
  debug_println("scan p  start/stop, state");
  debug_println("rda [MHz|off]  RDA5807 test");
  debug_println("r rpt  flash  reset");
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
  } else if (eq(c, "t")) {
    if (TEST_Active())
      TEST_Exit();
    else
      t_setup(false);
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
      debug_println("");
    }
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
  } else if (eq(c, "scan")) {
    if (TEST_Active())
      TEST_Exit();
    if (SCAN_IsActive())
      SCAN_Stop();
    else
      SCAN_Start();
    debug_println(SCAN_IsActive() ? "[scan] on" : "[scan] off");
  } else if (eq(c, "p")) {
    SCAN_PrintState();
  } else if (eq(c, "rda")) {
    char *a = next_tok(&p);
    if (!a) {
      uint16_t r2 = 0, r3 = 0, ra, rb;
      RDA5807_ReadReg(0x02u, &r2);
      RDA5807_ReadReg(0x03u, &r3);
      if (RDA5807_ReadStatus(&ra, &rb)) {
        debug_print("rda r2=");
        debug_u32(r2);
        debug_print(" r3=");
        debug_u32(r3);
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
      debug_println("[rda] off");
    } else {
      uint32_t f = parse_f10(a);
      if (f < RDA5807_F10_MIN || f > RDA5807_F10_MAX) {
        debug_println("[!] rda 87..108 MHz");
      } else {
        debug_println(RDA5807_Play(f, false) ? "[rda] ok" : "[rda] no answer");
      }
    }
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
