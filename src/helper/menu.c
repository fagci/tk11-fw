#include "menu.h"

#include "../ui/graphics.h"
#include "measurements.h"
#include "misc.h"

/* Перенос меню из k1-fw под клавиатуру TK11 (нет UP/DOWN/F):
 *   LEFT/RIGHT  — выбор пункта (с автоповтором);
 *   STAR/HASH   — изменить значение (+ / -), STAR = вверх, HASH = вниз;
 *   MENU        — войти в подменю / выполнить пункт (у значения — +1);
 *   EXIT        — назад / закрыть;
 *   цифры       — быстрый переход к пункту (1..9, 0 = 10-й).
 *
 * Улучшения относительно k1-fw:
 *   - компактный мелкий шрифт с настраиваемым шагом;
 *   - рамка/заголовок включаются флагами (крупное меню — без рамки);
 *   - окно прокрутки не оставляет пустых строк и не делит на ноль;
 *   - полоса прокрутки рисуется только когда нужно;
 *   - выбранный пункт всегда виден;
 *   - подменю не теряет позицию родителя, при входе индекс зажимается;
 *   - у пункта со значением значение справа, у подменю — стрелка. */

#define MENU_STACK_DEPTH 4

static Menu *s_stack[MENU_STACK_DEPTH];
static uint8_t s_top;

static Menu *s_active;

static void menu_init(Menu *m) {
  /* width == 0 — геометрия не задана: полоса под статусбаром (как k1-fw).
   * Явно заданные x/y/width/height (в т.ч. y == 0) не трогаем. */
  if (!m->width) {
    m->x = 0;
    m->y = MENU_Y;
    m->width = LCD_WIDTH;
    m->height = (uint8_t)(LCD_HEIGHT - MENU_Y);
  }

  if (!m->height)
    m->height = (uint8_t)(LCD_HEIGHT - m->y);

  if (!m->itemHeight)
    m->itemHeight = MENU_ITEM_H;

  if (m->num_items && m->i >= m->num_items)
    m->i = 0;

  if (m->on_enter)
    m->on_enter();
}

void MENU_Init(Menu *menu) {
  s_active = menu;
  s_top = 0;
  menu_init(menu);
}

void MENU_Deinit(void) { s_active = NULL; }

bool MENU_IsActive(void) { return s_active != NULL; }

void MENU_Render(void) {
  Menu *m = s_active;
  if (!m)
    return;

  FillRect(m->x, m->y, m->width, m->height, C_CLEAR);
  if (m->border)
    DrawRect(m->x, m->y, m->width, m->height, C_FILL);

  uint8_t px = m->x;
  uint8_t py = m->y;
  uint8_t pw = m->width;
  uint8_t ph = m->height;
  if (m->border || m->inset) {
    px++;
    py++;
    pw = (uint8_t)(pw - 2u);
    ph = (uint8_t)(ph - 2u);
  }

  uint8_t cy = py;
  uint8_t ch = ph;
  if (m->title_in_box && m->title) {
    PrintSmallEx((uint8_t)(px + 2), (uint8_t)(py + 5), POS_L, C_FILL, "%s",
                 m->title);
    DrawHLine(px, (int16_t)(py + 7), pw, C_FILL);
    cy = (uint8_t)(py + 8u);
    ch = (uint8_t)(ph - 8u);
  }

  if (!m->items || !m->num_items) {
    if (m->render_item)
      m->render_item(0, 0);
    return;
  }

  uint8_t rows = (uint8_t)(ch / m->itemHeight);
  if (!rows)
    rows = 1;

  const uint16_t visible = MIN(m->num_items, (uint16_t)rows);
  const bool scrollable = m->num_items > visible;

  uint16_t offset = 0;
  if (scrollable) {
    if (m->i >= visible)
      offset = (uint16_t)(m->i - (visible - 1u) / 2u);
    if (offset > m->num_items - visible)
      offset = (uint16_t)(m->num_items - visible);
  }

  const bool medium = m->itemHeight >= MENU_ITEM_H;
  const uint8_t right = (uint8_t)(px + pw - (scrollable ? 6u : 2u));

  for (uint16_t r = 0; r < visible; r++) {
    const uint16_t idx = (uint16_t)(offset + r);
    if (idx >= m->num_items)
      break;

    const MenuItem *item = &m->items[idx];
    const uint8_t y = (uint8_t)(cy + r * m->itemHeight);
    const uint8_t by =
        (uint8_t)(y + m->itemHeight - (medium ? 3u : 2u));

    if (m->render_item) {
      m->render_item(idx, (uint8_t)r);
    } else {
      if (medium)
        PrintMediumEx((uint8_t)(px + 2), by, POS_L, C_FILL, "%s", item->name);
      else
        PrintSmallEx((uint8_t)(px + 2), by, POS_L, C_FILL, "%s", item->name);

      if (item->submenu) {
        if (medium)
          PrintMediumEx(right, by, POS_R, C_FILL, ">");
        else
          PrintSmallEx(right, by, POS_R, C_FILL, ">");
      } else if (item->get_value_text) {
        char buf[24];
        item->get_value_text(item, buf, sizeof(buf));
        if (medium)
          PrintMediumEx(right, by, POS_R, C_FILL, "%s", buf);
        else
          PrintSmallEx(right, by, POS_R, C_FILL, "%s", buf);
      }
    }

    if (idx == m->i)
      FillRect(px, y, (int16_t)(pw - (scrollable ? 5u : 0u)), m->itemHeight,
               C_INVERT);
  }

  if (scrollable) {
    const uint8_t sx = (uint8_t)(px + pw - 2u);
    FillRect(sx, cy, 1, ch, C_FILL);
    uint16_t ty = (uint16_t)(cy + (uint32_t)m->i * (ch - 3u) /
                                     (m->num_items - 1u));
    FillRect((int16_t)(sx - 1), (int16_t)ty, 3, 3, C_FILL);
  }
}

bool MENU_Back(void) {
  if (!s_active)
    return false;

  if (s_top > 0) {
    s_active = s_stack[--s_top];
    menu_init(s_active);
    return true;
  }

  s_active = NULL;
  return false;
}

static bool handle_nav(KEY_Code_t key, KEY_State_t state) {
  if (key != KEY_LEFT && key != KEY_RIGHT)
    return false;

  if (state != KEY_EVENT_PRESS && state != KEY_EVENT_HOLD &&
      state != KEY_EVENT_REPEAT)
    return false;

  s_active->i = (uint16_t)IncDecU(s_active->i, 0, s_active->num_items,
                                  key == KEY_RIGHT);
  return true;
}

bool MENU_HandleInput(KEY_Code_t key, KEY_State_t state) {
  Menu *m = s_active;
  if (!m)
    return false;

  const bool has_items = m->items && m->num_items;

  if (handle_nav(key, state))
    return true;

  if (!has_items) {
    if (m->action && m->action(m->i, key, state))
      return true;
    return false;
  }

  const MenuItem *item = &m->items[m->i];

  /* Значение меняем на отпускании (один шаг) и на автоповторе. HOLD
   * пропускаем, иначе первое удержание даст лишний шаг. */
  if ((key == KEY_STAR || key == KEY_HASH) &&
      (state == KEY_EVENT_RELEASE || state == KEY_EVENT_REPEAT)) {
    if (item->change_value)
      item->change_value(item, key == KEY_STAR);
    return true;
  }

  if (state == KEY_EVENT_RELEASE) {
    switch (key) {
    case KEY_MENU:
      if (item->submenu) {
        if (s_top < MENU_STACK_DEPTH) {
          s_stack[s_top++] = m;
          s_active = item->submenu;
          s_active->i = 0;
          menu_init(s_active);
        }
        return true;
      }
      if (item->action)
        return item->action(item, key, state);
      if (item->change_value) {
        item->change_value(item, true);
        return true;
      }
      return true;

    case KEY_EXIT:
      return MENU_Back();

    default:
      if (key >= KEY_0 && key <= KEY_9) {
        uint16_t idx = (key == KEY_0) ? 9u : (uint16_t)(key - KEY_1);
        if (idx < m->num_items)
          m->i = idx;
        return true;
      }
      break;
    }
  }

  if (item->action && item->action(item, key, state))
    return true;

  return false;
}
