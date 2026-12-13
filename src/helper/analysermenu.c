#include "analysermenu.h"

#include "../driver/bk4819.h"
#include "../ui/graphics.h"
#include "menu.h"
#include "misc.h"

/* Меню настроек анализатора: быстрый доступ к регистрам BK4819, которые
 * влияют на АЧХ, шумодав и поведение тракта при перестройке. Порядок и
 * состав — как в k1-fw. */

static bool inMenu;
static uint8_t s_rx;

typedef struct {
  const char *name;
  uint8_t reg;
  uint8_t shift;
  uint8_t width;   /* битовая ширина поля; 0 = весь регистр */
  uint16_t maxVal; /* 0 = без ограничения */
  uint16_t step;   /* шаг изменения / делитель для отображения */
} RegDesc;

static const RegDesc regDescs[] = {
    {"VCO LDO", 0x1F, 12, 4, 15, 1},
    {"vReg", 0x1A, 12, 4, 15, 1},
    {"iBit", 0x1A, 8, 4, 15, 1},
    {"pllCp", 0x1F, 0, 4, 15, 1},
    {"BndSelTh", 0x3E, 0, 16, 0xFFFF, 100},

    {"DAC DRV2", 0x37, 8, 1, 1, 1},
    {"RF LDO", 0x37, 9, 1, 1, 1},
    {"ANA LDO", 0x37, 11, 1, 1, 1},
    {"DSP V", 0x37, 12, 3, 7, 1},
    {"GltchBW", 0x47, 1, 7, 0x7F, 1},
    {"Compand", 0x31, 3, 1, 1, 1},
    {"AVC", 0x4B, 5, 1, 1, 1},

    {"VCO Calib", 0x30, 15, 1, 1, 1},
    {"PLL VCO En", 0x30, 4, 4, 15, 1},
    {"RX Link En", 0x30, 10, 4, 15, 1},

    {"RF Filt BW", 0x43, 12, 3, 7, 1},
    {"WB Filt", 0x43, 9, 3, 7, 1},
    {"BW Mode", 0x43, 4, 2, 3, 1},

    {"LNA Short", 0x13, 8, 2, 3, 1},
    {"LNA", 0x13, 5, 3, 7, 1},
    {"MIX", 0x13, 3, 2, 3, 1},
    {"PGA", 0x13, 0, 3, 7, 1},

    {"IF Sel", 0x3D, 0, 16, 0xFFFF, 100},
    {"RX DCF", 0x7E, 3, 3, 7, 1},

    {"AFC Dis", 0x73, 4, 1, 1, 1},
    {"AFC Range", 0x73, 11, 3, 7, 1},

    {"AGC Disable", 0x7E, 15, 1, 1, 1},
    {"AGC Cnt", 0x7E, 12, 3, 7, 1},
    {"AGC Hi", 0x49, 7, 7, 127, 1},
    {"AGC Lo", 0x49, 0, 7, 127, 1},
};

#define REG_COUNT ARRAY_SIZE(regDescs)

static MenuItem menuItems[REG_COUNT];

static Menu analyserMenu = {
    .title = "Settings",
    .items = menuItems,
    .itemHeight = 7,
    .width = 60,
    .x = LCD_WIDTH - 60,
};

static int16_t dbmMin = -115;
static int16_t dbmMax = -40;

int16_t ANALYSERMENU_GetDbmMin(void) { return dbmMin; }
int16_t ANALYSERMENU_GetDbmMax(void) { return dbmMax; }
void ANALYSERMENU_SetDbmMin(int16_t v) { dbmMin = v; }
void ANALYSERMENU_SetDbmMax(int16_t v) { dbmMax = v; }
void ANALYSERMENU_SetReceiver(uint8_t rx) { s_rx = rx & 1u; }

static uint16_t regRead(uint8_t idx) {
  const RegDesc *d = &regDescs[idx];
  BK4819_SelectReceiver(s_rx);
  uint16_t regVal = BK4819_ReadRegister((BK4819_REGISTER_t)d->reg);
  if (d->width == 0)
    return regVal;
  return (regVal >> d->shift) & ((1u << d->width) - 1u);
}

static void regWrite(uint8_t idx, uint16_t val) {
  const RegDesc *d = &regDescs[idx];
  BK4819_SelectReceiver(s_rx);
  if (d->width == 0) {
    BK4819_WriteRegister((BK4819_REGISTER_t)d->reg, val);
  } else {
    uint16_t regVal = BK4819_ReadRegister((BK4819_REGISTER_t)d->reg);
    uint16_t mask = ((1u << d->width) - 1u) << d->shift;
    uint16_t newVal = (regVal & ~mask) | ((val << d->shift) & mask);
    BK4819_WriteRegister((BK4819_REGISTER_t)d->reg, newVal);
  }
  gRedrawScreen = TRUE;
}

static uint16_t regMaxVal(uint8_t idx) {
  const RegDesc *d = &regDescs[idx];
  if (d->maxVal)
    return d->maxVal;
  if (d->width)
    return (1u << d->width) - 1u;
  return 0xFFFF;
}

static void getVal(const MenuItem *item, char *buf, uint8_t buf_size) {
  uint8_t idx = item->setting;
  uint16_t v = regRead(idx);
  uint16_t s = regDescs[idx].step;
  snprintf(buf, buf_size, "%5u", (unsigned)((s > 1) ? (v / s) : v));
}

static void updateVal(const MenuItem *item, bool up) {
  uint8_t idx = item->setting;
  uint16_t v = regRead(idx);
  uint16_t maxV = regMaxVal(idx);
  uint16_t step = regDescs[idx].step;
  if (step == 0)
    step = 1;

  if (up)
    v = (v + step > maxV) ? 0 : v + step;
  else
    v = (v < step) ? maxV : v - step;
  regWrite(idx, v);
}

static void renderAnalyserMenuItem(uint16_t index, uint8_t visIndex) {
  const MenuItem *item = &analyserMenu.items[index];
  const uint8_t y = analyserMenu.y + visIndex * analyserMenu.itemHeight;
  const uint8_t by = y + analyserMenu.itemHeight - 2;

  char value_buf[8];
  item->get_value_text(item, value_buf, sizeof(value_buf));

  PrintSmall(analyserMenu.x + 2, by, "%s", item->name);
  PrintSmallEx(analyserMenu.x + analyserMenu.width - 2, by, POS_R, C_FILL,
               "%s", value_buf);
}

static void initMenu(void) {
  for (uint8_t i = 0; i < REG_COUNT; ++i) {
    MenuItem *m = &menuItems[i];
    m->name = regDescs[i].name;
    m->setting = i;
    m->get_value_text = getVal;
    m->change_value = updateVal;
    m->submenu = 0;
    m->action = 0;
  }

  analyserMenu.num_items = REG_COUNT;
  analyserMenu.render_item = renderAnalyserMenuItem;
  analyserMenu.y = MENU_Y;
  analyserMenu.height = LCD_HEIGHT - analyserMenu.y;
  MENU_Init(&analyserMenu);
}

void ANALYSERMENU_Draw(void) {
  if (inMenu)
    MENU_Render();
}

bool ANALYSERMENU_Key(KEY_Code_t key, KEY_State_t state) {
  if (state == KEY_EVENT_RELEASE && key == KEY_EXIT && inMenu) {
    inMenu = false;
    MENU_Deinit();
    return true;
  }

  if (inMenu && MENU_HandleInput(key, state))
    return true;

  return inMenu;
}

bool ANALYSERMENU_Toggle(void) {
  inMenu = !inMenu;
  if (inMenu)
    initMenu();
  else
    MENU_Deinit();
  return inMenu;
}

bool ANALYSERMENU_IsActive(void) { return inMenu; }
