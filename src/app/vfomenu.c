#include "vfomenu.h"

#include "../external/printf/printf.h"
#include "../helper/menu.h"
#include "misc.h"
#include "radio.h"

/* Меню радио (аналог VFO Params из k1-fw): параметры активного тракта.
 * Открывается коротким MENU в VFO. Рисуется узкой рамкой под статусбаром,
 * чтобы не перекрывать его и оставить видимой правую часть экрана VFO. */
#define VFO_MENU_W 64

static bool s_active;

static void get_receiver(const MenuItem *item, char *buf, uint8_t n) {
  (void)item;
  snprintf(buf, n, "%c", gActiveVfo ? 'B' : 'A');
}

static void change_receiver(const MenuItem *item, bool up) {
  (void)item;
  (void)up;
  RADIO_NextReceiver();
}

static void get_mod(const MenuItem *item, char *buf, uint8_t n) {
  (void)item;
  snprintf(buf, n, "%s", RADIO_ModName(gVfo[gActiveVfo].mod));
}

static void change_mod(const MenuItem *item, bool up) {
  (void)item;
  uint8_t m = gVfo[gActiveVfo].mod;
  m = up ? (uint8_t)((m + 1u) % RADIO_MOD_COUNT)
         : (uint8_t)((m + RADIO_MOD_COUNT - 1u) % RADIO_MOD_COUNT);
  RADIO_SetMod(m);
}

static void get_bw(const MenuItem *item, char *buf, uint8_t n) {
  (void)item;
  snprintf(buf, n, "%s", RADIO_BandwidthName(gVfo[gActiveVfo].bw));
}

static void change_bw(const MenuItem *item, bool up) {
  (void)item;
  uint8_t bw = gVfo[gActiveVfo].bw;
  bw = up ? (uint8_t)((bw + 1u) % 10u) : (uint8_t)((bw + 9u) % 10u);
  RADIO_SetBandwidth(bw);
}

static void get_step(const MenuItem *item, char *buf, uint8_t n) {
  (void)item;
  snprintf(buf, n, "%s", RADIO_StepName(gVfo[gActiveVfo].step));
}

static void change_step(const MenuItem *item, bool up) {
  (void)item;
  uint8_t count = RADIO_StepCount();
  uint8_t st = gVfo[gActiveVfo].step;
  st = up ? (uint8_t)((st + 1u) % count)
          : (uint8_t)((st + count - 1u) % count);
  RADIO_SetStep(st);
}

static void get_gain(const MenuItem *item, char *buf, uint8_t n) {
  (void)item;
  (void)n;
  bkAttToS(buf, RADIO_GainIndex());
}

static void change_gain(const MenuItem *item, bool up) {
  (void)item;
  uint8_t g = RADIO_GainIndex();
  g = up ? (uint8_t)((g + 1u) % 32u) : (uint8_t)((g + 31u) % 32u);
  RADIO_SetGainIndex(g);
}

static void get_sql(const MenuItem *item, char *buf, uint8_t n) {
  (void)item;
  snprintf(buf, n, "%u", RADIO_SquelchValue());
}

static void change_sql(const MenuItem *item, bool up) {
  (void)item;
  uint8_t v = RADIO_SquelchValue();
  v = up ? (uint8_t)((v + 1u) % 12u) : (uint8_t)((v + 11u) % 12u);
  RADIO_SetSquelchValue(v);
}

static const MenuItem vfoItems[] = {
    {.name = "Receiver",
     .get_value_text = get_receiver,
     .change_value = change_receiver},
    {.name = "Mod", .get_value_text = get_mod, .change_value = change_mod},
    {.name = "BW", .get_value_text = get_bw, .change_value = change_bw},
    {.name = "Step", .get_value_text = get_step, .change_value = change_step},
    {.name = "Gain", .get_value_text = get_gain, .change_value = change_gain},
    {.name = "Squelch",
     .get_value_text = get_sql,
     .change_value = change_sql},
};

static Menu vfoMenu = {
    .title = NULL,
    .items = vfoItems,
    .num_items = ARRAY_SIZE(vfoItems),
    .itemHeight = 7,
    .x = 0,
    .y = MENU_Y - 1,
    .width = VFO_MENU_W,
    .height = LCD_HEIGHT - (MENU_Y - 1),
    .border = true,
    .inset = true,
    .title_in_box = false,
};

void VFOMENU_Open(void) {
  s_active = true;
  MENU_Init(&vfoMenu);
}

void VFOMENU_Close(void) {
  if (!s_active)
    return;
  s_active = false;
  MENU_Deinit();
}

bool VFOMENU_Active(void) { return s_active; }

void VFOMENU_HandleKey(KEY_Code_t key, KEY_State_t event) {
  if (!s_active)
    return;

  /* A/B переключает приёмник, не закрывая меню: дальнейшие правки идут
   * в текущий тракт. */
  if (key == KEY_AB && event == KEY_EVENT_RELEASE) {
    RADIO_NextReceiver();
    return;
  }

  MENU_HandleInput(key, event);

  if (!MENU_IsActive())
    s_active = false;
}

void VFOMENU_Render(void) {
  if (s_active)
    MENU_Render();
}
