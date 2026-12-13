#include "loot.h"

#include "../driver/st7565.h"
#include "../driver/systick.h"
#include "../ui/graphics.h"
#include "../misc.h"
#include "radio.h"
#include "save.h"

#define ROWS 6u
#define ROW_Y 13u
#define ROW_H 6u

static Loot loot[LOOT_SIZE_MAX];
static uint16_t loot_count;

Loot *gLastActiveLoot;
static uint32_t last_active_f;

static bool s_open;
static uint16_t s_sel;
static uint16_t s_top;
static uint8_t s_sort;
static bool s_rev;

static Vfo s_saved[2];
static uint8_t s_saved_active;

static const char *const SORT_NAMES[] = {"time", "dur", "bl", "freq"};

static void relink(void) {
  gLastActiveLoot = last_active_f ? LOOT_Get(last_active_f) : 0;
}

uint16_t LOOT_Size(void) { return loot_count; }

Loot *LOOT_Item(uint16_t i) { return i < loot_count ? &loot[i] : 0; }

Loot *LOOT_Get(uint32_t f) {
  for (uint16_t i = 0; i < loot_count; i++)
    if (loot[i].f == f)
      return &loot[i];
  return 0;
}

int16_t LOOT_IndexOf(const Loot *item) {
  if (!item || item < loot || item >= loot + loot_count)
    return -1;
  return (int16_t)(item - loot);
}

void LOOT_Remove(uint16_t i) {
  if (i >= loot_count)
    return;
  if (last_active_f == loot[i].f)
    last_active_f = 0;
  for (uint16_t j = i; j + 1u < loot_count; j++)
    loot[j] = loot[j + 1u];
  loot_count--;
  relink();
}

void LOOT_Clear(void) {
  loot_count = 0;
  last_active_f = 0;
  gLastActiveLoot = 0;
}

Loot *LOOT_Add(uint32_t f) {
  Loot *p = LOOT_Get(f);
  if (p)
    return p;

  if (loot_count >= LOOT_SIZE_MAX) {
    /* FIFO: вытесняем первую незащищённую. */
    int16_t evict = -1;
    for (uint16_t i = 0; i < loot_count; i++) {
      if (!loot[i].blacklist && !loot[i].whitelist) {
        evict = (int16_t)i;
        break;
      }
    }
    if (evict < 0)
      return 0;
    LOOT_Remove((uint16_t)evict);
  }

  Loot *n = &loot[loot_count++];
  *n = (Loot){0};
  n->f = f;
  n->last_time = (uint16_t)(systick_ms() / 1000u);
  last_active_f = f;
  gLastActiveLoot = n;
  return n;
}

static void add_duration(Loot *it) {
  uint16_t now = (uint16_t)(systick_ms() / 1000u);
  if (!it->open)
    return;
  uint16_t d = (uint16_t)(now - it->last_time);
  if (d) {
    uint32_t v = (uint32_t)it->duration + d;
    it->duration = v > 0xFFFFu ? 0xFFFFu : (uint16_t)v;
  }
}

Loot *LOOT_Hit(uint32_t f, uint16_t rssi, uint8_t mod, uint8_t bw) {
  Loot *it = LOOT_Get(f);
  if (!it)
    it = LOOT_Add(f);
  if (!it)
    return 0;

  add_duration(it);
  if (!it->open && it->hits < 15u)
    it->hits++;
  it->last_time = (uint16_t)(systick_ms() / 1000u);
  it->open = true;
  it->modulation = mod & 7u;
  it->bw = bw & 7u;
  uint8_t pk = (uint8_t)(rssi > 511u ? 255u : (rssi >> 1));
  if (pk > it->peak)
    it->peak = pk;

  last_active_f = f;
  gLastActiveLoot = it;
  return it;
}

void LOOT_Close(uint32_t f) {
  Loot *it = LOOT_Get(f);
  if (!it)
    return;
  add_duration(it);
  it->open = false;
  it->last_time = (uint16_t)(systick_ms() / 1000u);
}

bool LOOT_IsSkipped(uint32_t f, uint32_t tol, bool monitor) {
  for (uint16_t i = 0; i < loot_count; i++) {
    const Loot *l = &loot[i];
    if (!l->blacklist && !l->whitelist)
      continue;
    uint32_t d = l->f > f ? l->f - f : f - l->f;
    if (d > tol)
      continue;
    if (l->blacklist)
      return true;
    if (!monitor)
      return true;
  }
  return false;
}

void LOOT_BlacklistLast(void) {
  if (gLastActiveLoot) {
    gLastActiveLoot->whitelist = false;
    gLastActiveLoot->blacklist = true;
  }
}

void LOOT_WhitelistLast(void) {
  if (gLastActiveLoot) {
    gLastActiveLoot->blacklist = false;
    gLastActiveLoot->whitelist = true;
  }
}

void LOOT_BlacklistF(uint32_t f) {
  Loot *it = LOOT_Get(f);
  if (!it)
    it = LOOT_Add(f);
  if (!it)
    return;
  it->whitelist = false;
  it->blacklist = true;
  last_active_f = f;
  gLastActiveLoot = it;
}

void LOOT_WhitelistF(uint32_t f) {
  Loot *it = LOOT_Get(f);
  if (!it)
    it = LOOT_Add(f);
  if (!it)
    return;
  it->blacklist = false;
  it->whitelist = true;
  last_active_f = f;
  gLastActiveLoot = it;
}

void LOOT_ToggleBlacklist(Loot *item) {
  if (!item)
    return;
  item->whitelist = false;
  item->blacklist = !item->blacklist;
}

void LOOT_ToggleWhitelist(Loot *item) {
  if (!item)
    return;
  item->blacklist = false;
  item->whitelist = !item->whitelist;
}

uint32_t LOOT_SecondsAgo(const Loot *item) {
  uint16_t now = (uint16_t)(systick_ms() / 1000u);
  return (uint16_t)(now - item->last_time);
}

/* --- Сортировка --------------------------------------------------------- */

static bool cmp(uint8_t mode, const Loot *a, const Loot *b) {
  switch (mode) {
  case 0:
    return LOOT_SecondsAgo(a) > LOOT_SecondsAgo(b);
  case 1:
    return a->duration < b->duration;
  case 2:
    return a->blacklist < b->blacklist;
  default:
    return a->f > b->f;
  }
}

static void loot_sort(uint8_t mode, bool reverse) {
  for (uint16_t i = 0; i + 1u < loot_count; i++) {
    bool swapped = false;
    for (uint16_t j = 0; j + 1u < (uint16_t)(loot_count - i); j++) {
      if (cmp(mode, &loot[j], &loot[j + 1u]) ^ reverse) {
        Loot tmp = loot[j];
        loot[j] = loot[j + 1u];
        loot[j + 1u] = tmp;
        swapped = true;
      }
    }
    if (!swapped)
      break;
  }
  relink();
}

/* --- Экран -------------------------------------------------------------- */

static void clamp_sel(void) {
  uint16_t n = LOOT_Size();
  if (!n) {
    s_sel = s_top = 0;
    return;
  }
  if (s_sel >= n)
    s_sel = (uint16_t)(n - 1u);
  if (s_sel < s_top)
    s_top = s_sel;
  if (s_sel >= s_top + ROWS)
    s_top = (uint16_t)(s_sel - ROWS + 1u);
}

static void tune_sel(void) {
  Loot *it = LOOT_Item(s_sel);
  if (!it)
    return;
  RADIO_ApplyBand(it->f, gVfo[gActiveVfo].step,
                  RADIO_ScanFilter(gActiveVfo, it->f));
  RADIO_Poll();
}

static void loot_close(bool keep) {
  if (!keep) {
    gVfo[0] = s_saved[0];
    gVfo[1] = s_saved[1];
    gActiveVfo = s_saved_active;
    RADIO_Apply();
  } else {
    SAVE_MarkDirty();
  }
  s_open = false;
}

bool LOOT_IsActive(void) { return s_open; }

void LOOT_Open(void) {
  if (s_open)
    return;
  s_saved[0] = gVfo[0];
  s_saved[1] = gVfo[1];
  s_saved_active = gActiveVfo;

  s_open = true;
  s_sel = 0;
  s_top = 0;
  if (gLastActiveLoot) {
    int16_t i = LOOT_IndexOf(gLastActiveLoot);
    if (i >= 0)
      s_sel = (uint16_t)i;
  }
  clamp_sel();
  tune_sel();
}

static void move(int8_t d) {
  uint16_t n = LOOT_Size();
  if (!n)
    return;
  if (d < 0)
    s_sel = s_sel ? (uint16_t)(s_sel - 1u) : (uint16_t)(n - 1u);
  else
    s_sel = (uint16_t)((s_sel + 1u) % n);
  clamp_sel();
  tune_sel();
}

static void sort_by(uint8_t m) {
  Loot *cur = LOOT_Item(s_sel);
  uint32_t f = cur ? cur->f : 0;
  if (s_sort == m)
    s_rev = !s_rev;
  else {
    s_sort = m;
    s_rev = false;
  }
  loot_sort(s_sort, s_rev);
  if (f) {
    int16_t i = LOOT_IndexOf(LOOT_Get(f));
    s_sel = i < 0 ? 0 : (uint16_t)i;
  }
  s_top = 0;
  clamp_sel();
}

void LOOT_HandleKey(KEY_Code_t key, KEY_State_t event) {
  if (!s_open)
    return;

  if (event == KEY_EVENT_HOLD && key == KEY_0) {
    LOOT_Clear();
    return;
  }
  if (event != KEY_EVENT_RELEASE)
    return;

  switch (key) {
  case KEY_LEFT:
    move(-1);
    break;
  case KEY_RIGHT:
    move(+1);
    break;
  case KEY_1:
  case KEY_2:
  case KEY_3:
  case KEY_4:
    sort_by((uint8_t)(key - KEY_1));
    break;
  case KEY_SIDE1:
    LOOT_ToggleBlacklist(LOOT_Item(s_sel));
    break;
  case KEY_SIDE2:
    LOOT_ToggleWhitelist(LOOT_Item(s_sel));
    break;
  case KEY_0:
    if (LOOT_Size()) {
      LOOT_Remove(s_sel);
      clamp_sel();
      tune_sel();
    }
    break;
  case KEY_MENU:
  case KEY_PTT:
  case KEY_PTT2:
    tune_sel();
    loot_close(true);
    break;
  case KEY_EXIT:
    loot_close(false);
    break;
  default:
    break;
  }
}

void LOOT_Render(void) {
  if (!s_open)
    return;

  UI_ClearStatus();
  UI_ClearScreen();

  uint16_t n = LOOT_Size();
  clamp_sel();

  PrintSmallEx(0, 6, POS_L, C_FILL, "LOOT %u/%u",
               n ? (unsigned)(s_sel + 1u) : 0u, (unsigned)n);
  PrintSmallEx(LCD_WIDTH - 1, 6, POS_R, C_FILL, "%s%s", SORT_NAMES[s_sort],
               s_rev ? "R" : "");
  DrawHLine(0, 8, LCD_WIDTH, C_FILL);

  for (uint8_t r = 0; r < ROWS; r++) {
    uint16_t i = (uint16_t)(s_top + r);
    if (i >= n)
      break;
    Loot *it = LOOT_Item(i);
    char flag = it->blacklist ? '-' : it->whitelist ? '+' : it->open ? '*' : ' ';
    uint8_t y = (uint8_t)(ROW_Y + 1u + r * ROW_H);
    PrintSmallEx(0, y, POS_L, C_FILL, "%c%c", i == s_sel ? '>' : ' ', flag);
    PrintSmallEx(8, y, POS_L, C_FILL, "%u.%05u", it->f / MHZ, it->f % MHZ);
    PrintSmallEx(LCD_WIDTH - 1, y, POS_R, C_FILL, "%us", it->duration);
  }

  if (n) {
    Loot *it = LOOT_Item(s_sel);
    PrintSmallEx(0, 51, POS_L, C_FILL, "%s %s %ddBm %us h%u",
                 RADIO_ModName(it->modulation), RADIO_BandwidthName(it->bw),
                 (int)it->peak - 160, it->duration, it->hits);
  } else {
    PrintSmallEx(0, 51, POS_L, C_FILL, "EMPTY");
  }

  PrintSmallEx(0, 57, POS_L, C_FILL, "S1=BL S2=WL 0=DEL");
  PrintSmallEx(0, 62, POS_L, C_FILL, "1-4=SORT MENU=VFO");
  PrintSmallEx(LCD_WIDTH - 1, 62, POS_R, C_FILL, "EXIT");
  ST7565_Blit();
}
