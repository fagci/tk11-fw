#ifndef HELPER_MENU_H
#define HELPER_MENU_H

#include "../driver/keyboard.h"
#include "../driver/st7565.h"
#include <stdint.h>

#define MENU_Y 7
#define MENU_ITEM_H 11

typedef struct Menu Menu;

typedef struct MenuItem {
  const char *name;
  uint8_t setting;
  void (*get_value_text)(const struct MenuItem *item, char *buf,
                         uint8_t buf_size);
  void (*change_value)(const struct MenuItem *item, bool up);
  Menu *submenu;
  bool (*action)(const struct MenuItem *item, KEY_Code_t key,
                 KEY_State_t state);
} MenuItem;

struct Menu {
  const char *title;
  const MenuItem *items;
  uint16_t num_items;
  uint16_t i;
  void (*render_item)(uint16_t index, uint8_t vis_index);
  void (*on_enter)(void);
  bool (*action)(const uint16_t index, KEY_Code_t key, KEY_State_t state);
  uint8_t itemHeight;
  uint8_t x;
  uint8_t y;
  uint8_t width;
  uint8_t height;
  bool border;      /* рисовать рамку по периметру */
  bool inset;       /* отступ содержимого от края (1 px) */
  bool title_in_box; /* заголовок внутри области + разделитель */
};

void MENU_Init(Menu *menu);
void MENU_Deinit(void);
bool MENU_IsActive(void);
void MENU_Render(void);
bool MENU_HandleInput(KEY_Code_t key, KEY_State_t state);
bool MENU_Back(void);

#endif /* end of include guard: HELPER_MENU_H */
