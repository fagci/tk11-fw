#include "settings.h"

#include "../driver/st7565.h"
#include "../external/printf/printf.h"
#include "../helper/menu.h"
#include "misc.h"
#include "radio.h"
#include "scan.h"
#include "torch.h"

/* Настройки, которые имеет смысл менять на приёмнике TK11. Всё остальное
 * из k1-fw (TX, батарея, подсветка по шумодаву, EQ) здесь неприменимо. */
typedef enum {
  ST_CONTRAST,
  ST_BACKLIGHT,
  ST_RSSI,
  ST_MULTIWATCH,
  ST_SQL,
  ST_GAIN,
  ST_TORCH,
  ST_SCAN_DWELL,
  ST_SCAN_CONFIRM,
  ST_SCAN_MARGIN,
  ST_SCAN_NOISE,
  ST_SCAN_GLITCH,
  ST_SCAN_NEED,
} SettingId;

static uint8_t s_contrast = 10; /* ST7565_Init ставит 10 */
static bool s_active;

static uint32_t step_val(uint32_t v, uint32_t min, uint32_t max, uint32_t step,
                         bool up) {
  if (up)
    return (v + step > max) ? min : v + step;
  return (v < min + step) ? max : v - step;
}

static uint32_t setting_get(uint8_t s) {
  switch (s) {
  case ST_CONTRAST:
    return s_contrast;
  case ST_BACKLIGHT:
    return ST7565_BacklightState();
  case ST_RSSI:
    return RADIO_RssiUpdatesEnabled();
  case ST_MULTIWATCH:
    return RADIO_MultiwatchOn();
  case ST_SQL:
    return RADIO_SquelchValue();
  case ST_GAIN:
    return RADIO_GainIndex();
  case ST_TORCH:
    return TORCH_IsOn();
  case ST_SCAN_DWELL:
    return SCAN_Dwell();
  case ST_SCAN_CONFIRM:
    return SCAN_Confirm();
  case ST_SCAN_MARGIN:
    return SCAN_Margin();
  case ST_SCAN_NOISE:
    return SCAN_NoiseMargin();
  case ST_SCAN_GLITCH:
    return SCAN_GlitchMax();
  case ST_SCAN_NEED:
    return SCAN_ConfirmNeed();
  default:
    return 0;
  }
}

static void setting_set(uint8_t s, uint32_t v) {
  switch (s) {
  case ST_CONTRAST:
    if (v > 40u)
      v = 40u;
    s_contrast = (uint8_t)v;
    ST7565_SetContrast(s_contrast);
    break;
  case ST_BACKLIGHT:
    ST7565_Backlight(v != 0);
    break;
  case ST_RSSI:
    RADIO_SetRssiUpdates(v != 0);
    break;
  case ST_MULTIWATCH:
    RADIO_SetMultiwatch(v != 0);
    break;
  case ST_SQL:
    RADIO_SetSquelchValue((uint8_t)v);
    break;
  case ST_GAIN:
    RADIO_SetGainIndex((uint8_t)v);
    break;
  case ST_TORCH:
    TORCH_Set(v != 0);
    break;
  case ST_SCAN_DWELL:
    SCAN_SetDwell(v);
    break;
  case ST_SCAN_CONFIRM:
    SCAN_SetConfirm(v);
    break;
  case ST_SCAN_MARGIN:
    SCAN_SetMargin((uint16_t)v);
    break;
  case ST_SCAN_NOISE:
    SCAN_SetNoiseMargin((uint8_t)v);
    break;
  case ST_SCAN_GLITCH:
    SCAN_SetGlitchMax((uint8_t)v);
    break;
  case ST_SCAN_NEED:
    SCAN_SetConfirmNeed((uint8_t)v);
    break;
  default:
    break;
  }
}

static void setting_step(uint8_t s, bool up) {
  uint32_t v = setting_get(s);

  switch (s) {
  case ST_BACKLIGHT:
  case ST_RSSI:
  case ST_MULTIWATCH:
  case ST_TORCH:
    v = !v;
    break;
  case ST_CONTRAST:
    v = step_val(v, 0, 40, 1, up);
    break;
  case ST_SQL:
    v = step_val(v, 0, 11, 1, up);
    break;
  case ST_GAIN:
    v = step_val(v, 0, 31, 1, up);
    break;
  case ST_SCAN_DWELL:
    v = step_val(v, 50, 5000, 50, up);
    break;
  case ST_SCAN_CONFIRM:
    v = step_val(v, 10, 2000, 10, up);
    break;
  case ST_SCAN_MARGIN:
    v = step_val(v, 0, 128, 1, up);
    break;
  case ST_SCAN_NOISE:
    v = step_val(v, 0, 64, 1, up);
    break;
  case ST_SCAN_GLITCH:
    v = step_val(v, 0, 128, 1, up);
    break;
  case ST_SCAN_NEED:
    v = step_val(v, 1, 10, 1, up);
    break;
  default:
    break;
  }

  setting_set(s, v);
}

static void get_val(const MenuItem *item, char *buf, uint8_t buf_size) {
  const uint8_t s = item->setting;
  const uint32_t v = setting_get(s);

  switch (s) {
  case ST_BACKLIGHT:
  case ST_RSSI:
  case ST_MULTIWATCH:
  case ST_TORCH:
    snprintf(buf, buf_size, "%s", v ? "On" : "Off");
    break;
  case ST_GAIN:
    bkAttToS(buf, (uint8_t)v);
    break;
  case ST_SCAN_DWELL:
    snprintf(buf, buf_size, "%uus", v);
    break;
  case ST_SCAN_CONFIRM:
    snprintf(buf, buf_size, "%ums", v);
    break;
  case ST_SCAN_MARGIN:
    snprintf(buf, buf_size, "R%u", v);
    break;
  case ST_SCAN_NOISE:
    snprintf(buf, buf_size, "N%u", v);
    break;
  case ST_SCAN_GLITCH:
    snprintf(buf, buf_size, "G%u", v);
    break;
  case ST_SCAN_NEED:
    snprintf(buf, buf_size, "x%u", v);
    break;
  default:
    snprintf(buf, buf_size, "%u", v);
    break;
  }
}

static void change_val(const MenuItem *item, bool up) {
  setting_step(item->setting, up);
}

/* --- Меню ---------------------------------------------------------------- */

/* Главное меню: крупный шрифт, без рамки. */
#define MAIN_MENU_LAYOUT                                                       \
  .x = 0, .y = 0, .width = LCD_WIDTH, .height = LCD_HEIGHT,                     \
  .itemHeight = MENU_ITEM_H, .border = false, .inset = true,                   \
  .title_in_box = true

static const MenuItem displayItems[] = {
    {.name = "Contrast",
     .setting = ST_CONTRAST,
     .get_value_text = get_val,
     .change_value = change_val},
    {.name = "Backlight",
     .setting = ST_BACKLIGHT,
     .get_value_text = get_val,
     .change_value = change_val},
    {.name = "RSSI poll",
     .setting = ST_RSSI,
     .get_value_text = get_val,
     .change_value = change_val},
};

static Menu displayMenu = {
    .title = "Display",
    .items = displayItems,
    .num_items = ARRAY_SIZE(displayItems),
    MAIN_MENU_LAYOUT,
};

static const MenuItem scanItems[] = {
    {.name = "Dwell",
     .setting = ST_SCAN_DWELL,
     .get_value_text = get_val,
     .change_value = change_val},
    {.name = "Confirm",
     .setting = ST_SCAN_CONFIRM,
     .get_value_text = get_val,
     .change_value = change_val},
    {.name = "RSSI marg",
     .setting = ST_SCAN_MARGIN,
     .get_value_text = get_val,
     .change_value = change_val},
    {.name = "Noise max",
     .setting = ST_SCAN_NOISE,
     .get_value_text = get_val,
     .change_value = change_val},
    {.name = "Glitch max",
     .setting = ST_SCAN_GLITCH,
     .get_value_text = get_val,
     .change_value = change_val},
    {.name = "Confirm win",
     .setting = ST_SCAN_NEED,
     .get_value_text = get_val,
     .change_value = change_val},
};

static Menu scanMenu = {
    .title = "Scan",
    .items = scanItems,
    .num_items = ARRAY_SIZE(scanItems),
    MAIN_MENU_LAYOUT,
};

static const MenuItem radioItems[] = {
    {.name = "Multiwatch",
     .setting = ST_MULTIWATCH,
     .get_value_text = get_val,
     .change_value = change_val},
    {.name = "SQL level",
     .setting = ST_SQL,
     .get_value_text = get_val,
     .change_value = change_val},
    {.name = "Gain",
     .setting = ST_GAIN,
     .get_value_text = get_val,
     .change_value = change_val},
};

static Menu radioMenu = {
    .title = "Radio",
    .items = radioItems,
    .num_items = ARRAY_SIZE(radioItems),
    MAIN_MENU_LAYOUT,
};

static const MenuItem rootItems[] = {
    {.name = "Display", .submenu = &displayMenu},
    {.name = "Scan", .submenu = &scanMenu},
    {.name = "Radio", .submenu = &radioMenu},
    {.name = "Torch",
     .setting = ST_TORCH,
     .get_value_text = get_val,
     .change_value = change_val},
};

static Menu settingsRoot = {
    .title = "Settings",
    .items = rootItems,
    .num_items = ARRAY_SIZE(rootItems),
    MAIN_MENU_LAYOUT,
};

void SETTINGS_Init(void) { ST7565_SetContrast(s_contrast); }

void SETTINGS_Open(void) {
  s_active = true;
  MENU_Init(&settingsRoot);
}

void SETTINGS_Close(void) {
  if (!s_active)
    return;
  s_active = false;
  MENU_Deinit();
}

bool SETTINGS_Active(void) { return s_active; }

void SETTINGS_HandleKey(KEY_Code_t key, KEY_State_t event) {
  if (!s_active)
    return;

  MENU_HandleInput(key, event);

  if (!MENU_IsActive())
    s_active = false;
}

void SETTINGS_Render(void) {
  if (s_active)
    MENU_Render();
}
