#include "vfo.h"

#include "../driver/st7565.h"
#include "../driver/systick.h"
#include "../helper/measurements.h"
#include "../misc.h"
#include "../ui/graphics.h"
#include "fc.h"
#include "loot.h"
#include "radio.h"
#include "scan.h"
#include "torch.h"

/* Ввод частоты в стиле rt860-fw (NumVal из rt880): цифры — мегагерцы,
 * точка ставится автоматически при переполнении целой части либо вручную
 * клавишей `*`. */
#define EDIT_MAX_INT 1300u
#define EDIT_MAX_FRAC 5u
#define MSG_MS 1500u

static const uint32_t POW10[] = {1, 10, 100, 1000, 10000, 100000};

static bool s_edit;
static bool s_side2_pending;
static char s_buf[12];
static uint8_t s_len;
static uint8_t s_frac;
static bool s_dot;

static char s_msg[12];
static uint32_t s_msg_until;

static void set_msg(const char *m) {
  uint8_t i = 0;
  while (m[i] && i < sizeof(s_msg) - 1u) {
    s_msg[i] = m[i];
    i++;
  }
  s_msg[i] = 0;
  s_msg_until = systick_ms() + MSG_MS;
}

static bool msg_active(void) {
  return s_msg[0] && (int32_t)(s_msg_until - systick_ms()) > 0;
}

static void edit_start(void) {
  s_edit = true;
  s_len = 0;
  s_frac = 0;
  s_dot = false;
  s_buf[0] = 0;
}

static void edit_abort(void) {
  s_edit = false;
  s_len = 0;
  s_frac = 0;
  s_dot = false;
  s_buf[0] = 0;
}

static uint32_t edit_int_part(void) {
  uint32_t v = 0;
  for (uint8_t i = 0; i < s_len; i++) {
    if (s_buf[i] == '.')
      break;
    v = v * 10u + (uint32_t)(s_buf[i] - '0');
  }
  return v;
}

static void edit_add(uint8_t digit) {
  if (s_len >= sizeof(s_buf) - 2u)
    return;
  if (s_dot && s_frac >= EDIT_MAX_FRAC)
    return;

  if (!s_dot && s_len > 0u) {
    uint32_t new_int = edit_int_part() * 10u + digit;
    if (new_int > EDIT_MAX_INT) {
      s_buf[s_len++] = '.';
      s_buf[s_len] = 0;
      s_dot = true;
      s_frac = 0;
    }
  }
  if (s_len >= sizeof(s_buf) - 2u)
    return;

  s_buf[s_len++] = (char)('0' + digit);
  s_buf[s_len] = 0;
  if (s_dot)
    s_frac++;
}

static void edit_dot(void) {
  if (s_dot || s_len == 0u || s_len >= sizeof(s_buf) - 2u)
    return;
  s_buf[s_len++] = '.';
  s_buf[s_len] = 0;
  s_dot = true;
  s_frac = 0;
}

static void edit_backspace(void) {
  if (!s_len) {
    edit_abort();
    return;
  }
  s_len--;
  if (s_buf[s_len] == '.') {
    s_dot = false;
    s_frac = 0;
  } else if (s_dot && s_frac > 0u) {
    s_frac--;
  }
  s_buf[s_len] = 0;
  if (!s_len)
    edit_abort();
}

static uint32_t edit_value(void) {
  uint32_t int_part = 0;
  uint32_t frac = 0;
  uint8_t fd = 0;
  bool dot = false;

  for (uint8_t i = 0; i < s_len; i++) {
    char c = s_buf[i];
    if (c == '.') {
      dot = true;
    } else if (c >= '0' && c <= '9') {
      if (dot) {
        frac = frac * 10u + (uint32_t)(c - '0');
        fd++;
      } else {
        int_part = int_part * 10u + (uint32_t)(c - '0');
      }
    }
  }
  uint32_t v = int_part * MHZ;
  if (fd) {
    if (fd > EDIT_MAX_FRAC)
      fd = EDIT_MAX_FRAC;
    v += frac * POW10[EDIT_MAX_FRAC - fd];
  }
  return v;
}

static void edit_confirm(void) {
  if (!s_edit)
    return;
  if (!s_len) {
    edit_abort();
    return;
  }

  uint32_t f = edit_value();
  if (f > EDIT_MAX_INT * MHZ) {
    set_msg("RANGE");
    return;
  }
  if (RADIO_TuneTo(f)) {
    edit_abort();
    set_msg("TUNED");
  } else {
    set_msg("RANGE");
  }
}

static void handle_edit_key(KEY_Code_t key, KEY_State_t event) {
  if (event == KEY_EVENT_PRESS) {
    if (key >= KEY_0 && key <= KEY_9) {
      edit_add((uint8_t)(key - KEY_0));
      return;
    }
  }
  if (event != KEY_EVENT_RELEASE)
    return;

  switch (key) {
  case KEY_STAR:
    edit_dot();
    break;
  case KEY_HASH:
    edit_backspace();
    break;
  case KEY_MENU:
  case KEY_PTT:
  case KEY_PTT2:
    edit_confirm();
    break;
  case KEY_EXIT:
    edit_abort();
    break;
  default:
    break;
  }
}

void VFO_HandleKey(KEY_Code_t key, KEY_State_t event) {
  /* Долгая 4 — частотомер FC на двух приёмниках. */
  if (event == KEY_EVENT_HOLD && key == KEY_4) {
    if (s_edit)
      edit_abort();
    FC_Start();
    return;
  }

  /* Долгая 5 — мультидиапазонный сканер по выбранным диапазонам. */
  if (event == KEY_EVENT_HOLD && key == KEY_5) {
    if (s_edit)
      edit_abort();
    SCAN_Start();
    return;
  }

  /* Долгая SIDE2 — фонарь; короткое нажатие (по отпусканию) — шумодав RX1. */
  if (event == KEY_EVENT_HOLD && key == KEY_SIDE2) {
    s_side2_pending = false;
    set_msg(TORCH_Toggle() ? "TORCH ON" : "TORCH OFF");
    return;
  }

  if (s_edit) {
    handle_edit_key(key, event);
    return;
  }

  /* Цифра сразу открывает ввод (как в rt860). */
  if (event == KEY_EVENT_PRESS && key >= KEY_0 && key <= KEY_9) {
    edit_start();
    edit_add((uint8_t)(key - KEY_0));
    return;
  }

  if (event == KEY_EVENT_PRESS && key == KEY_SIDE1) {
    RADIO_ToggleSquelch(0);
    return;
  }
  /* SIDE2: короткое — шумодав RX1, долгое — подсветка (см. выше), поэтому
     шумодав переключаем только на отпускании, если долгого нажатия не было. */
  if (event == KEY_EVENT_PRESS && key == KEY_SIDE2) {
    s_side2_pending = true;
    return;
  }
  if (event == KEY_EVENT_RELEASE && key == KEY_SIDE2) {
    if (s_side2_pending) {
      s_side2_pending = false;
      RADIO_ToggleSquelch(1);
    }
    return;
  }

  if (event == KEY_EVENT_PRESS || event == KEY_EVENT_HOLD ||
      event == KEY_EVENT_REPEAT) {
    if (key == KEY_RIGHT)
      RADIO_NextStep(+1);
    else if (key == KEY_LEFT)
      RADIO_NextStep(-1);
    else if (event == KEY_EVENT_HOLD && key == KEY_AB)
      RADIO_NextBandwidth(); /* длинное A/B — полоса ПЧ */
    else if (event == KEY_EVENT_HOLD && key == KEY_VM) {
      RADIO_ToggleRssiUpdates();
      set_msg(RADIO_RssiUpdatesEnabled() ? "RSSI ON" : "RSSI OFF");
    }
    return;
  }

  if (event != KEY_EVENT_RELEASE)
    return;

  switch (key) {
  case KEY_BAND:
    SCAN_OpenSelector(); /* короткое BAND — список диапазонов */
    break;
  case KEY_MENU:
    RADIO_NextMod();
    break;
  case KEY_AB:
    RADIO_NextReceiver(); /* короткое A/B — приёмник/VFO */
    break;
  case KEY_VM:
    RADIO_NextStepSize();
    break;
  case KEY_STAR:
    LOOT_Open();
    break;
  default:
    break;
  }
}

/* Полоса RSSI: рамка 3 px, заполнение по уровню. */
static void draw_rssi_strip(uint8_t vfo, uint8_t y) {
  uint16_t raw = RADIO_RssiRawAt(vfo);
  uint8_t w = (uint8_t)ConvertDomain(raw, RSSI_MIN, RSSI_MAX, 0, LCD_WIDTH);

  DrawHLine(0, y, LCD_WIDTH, C_FILL);
  if (w)
    FillRect(0, (int16_t)(y + 1), w, 1, C_FILL);
  DrawHLine(0, (int16_t)(y + 2), LCD_WIDTH, C_FILL);
}

static void draw_vfo_block(uint8_t i, uint8_t big_y, uint8_t meta_y) {
  Vfo *v = &gVfo[i];
  bool act = (i == gActiveVfo);

  if (s_edit && act) {
    PrintBiggestDigitsEx(LCD_WIDTH - 1, big_y, POS_R, C_FILL, "%s",
                         s_len ? s_buf : "0");
  } else {
    PrintBiggestDigitsEx(LCD_WIDTH - 1, big_y, POS_R, C_FILL, "%u.%05u",
                         v->f10 / MHZ, v->f10 % MHZ);
  }

  /* Буква тракта слева; активный помечен '>'. */
  PrintMediumEx(0, big_y, POS_L, C_FILL, "%c%c", act ? '>' : ' ', i ? 'B' : 'A');

  if (act && RADIO_IsRda())
    PrintSmallEx(0, meta_y, POS_L, C_FILL, "%s %s RDA",
                 RADIO_FilterName(v->filter), RADIO_ModName(v->mod));
  else
    PrintSmallEx(0, meta_y, POS_L, C_FILL, "%s %s %ddBm %c",
                 RADIO_FilterName(v->filter), RADIO_ModName(v->mod),
                 RADIO_RssiDbmAt(i), v->sql_open ? 'O' : 'C');

  PrintSmallEx(LCD_WIDTH - 1, meta_y, POS_R, C_FILL, "r%u n%u",
               RADIO_RssiRawAt(i), RADIO_NoiseAt(i));
}

void VFO_Render(void) {
  UI_ClearStatus();
  UI_ClearScreen();

  Vfo *a = &gVfo[gActiveVfo];

  PrintSmallEx(0, 6, POS_L, C_FILL, "VFO %c", gActiveVfo ? 'B' : 'A');
  PrintSmallEx(LCD_WIDTH - 1, 6, POS_R, C_FILL, "%s %s %s",
               RADIO_ModName(a->mod), RADIO_BandwidthName(a->bw),
               RADIO_StepName(a->step));
  DrawHLine(0, 8, LCD_WIDTH, C_FILL);

  draw_vfo_block(0, 22, 28);
  draw_rssi_strip(0, 29);
  draw_vfo_block(1, 46, 52);
  draw_rssi_strip(1, 53);

  if (msg_active())
    PrintSmallEx(0, 62, POS_L, C_FILL, "%s", s_msg);
  else if (s_edit)
    PrintSmallEx(0, 62, POS_L, C_FILL, "ENTRY MHz *=. #=DEL");
  else
    PrintSmallEx(0, 62, POS_L, C_FILL, "%s",
                 RADIO_RssiUpdatesEnabled() ? "BAND 5=SCAN *=LOOT" : "RSSI OFF");

  PrintSmallEx(LCD_WIDTH - 1, 62, POS_R, C_FILL, "%s",
               s_edit ? "MENU=OK" : "SIDE=SQL");

  ST7565_Blit();
}
