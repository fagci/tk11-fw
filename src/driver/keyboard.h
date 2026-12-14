#ifndef __KEYBOARD_H__
#define __KEYBOARD_H__

#include "type.h"

typedef enum {
  KEY_NONE = 0,
  KEY_MENU,
  KEY_LEFT,
  KEY_RIGHT,
  KEY_EXIT,
  KEY_AB,
  KEY_VM,
  KEY_BAND,
  KEY_0,
  KEY_1,
  KEY_2,
  KEY_3,
  KEY_4,
  KEY_5,
  KEY_6,
  KEY_7,
  KEY_8,
  KEY_9,
  KEY_STAR,
  KEY_HASH,
  KEY_SIDE1,
  KEY_SIDE2,
  KEY_PTT,
  KEY_PTT2,
  KEY_COUNT
} KEY_Code_t;

typedef enum {
  KEY_EVENT_PRESS = 0,
  KEY_EVENT_RELEASE,
  KEY_EVENT_HOLD,
  KEY_EVENT_REPEAT,
} KEY_State_t;

typedef struct {
  uint16_t debounce_ms;
  uint16_t hold_delay_ms;
  uint16_t repeat_delay_ms;
  bool repeat_enabled;
} key_timing_config_t;

typedef void (*key_event_callback_t)(KEY_Code_t key, KEY_State_t event);

void keyboard_init(key_event_callback_t callback);
void keyboard_set_timing(const key_timing_config_t *config);
key_timing_config_t keyboard_get_default_timing(void);
void keyboard_tick(uint32_t now_ms);
/* Только матрица (без PTT-ADC): можно звать каждый цикл для высокой частоты
 * скана — комбинационные частоты уходят выше звукового диапазона. */
void keyboard_scan(uint32_t now_ms);
/* Только PTT-ADC (тяжёлый SAR): звать раз в 1 мс. */
void keyboard_ptt(uint32_t now_ms);
bool keyboard_is_pressed(KEY_Code_t key);
uint16_t keyboard_ptt_raw(void);

/* WFI: в покое все KEY_OUT низкие, KEY_IN на negedge будят ядро. */
void keyboard_idle_disarm(void);
bool keyboard_idle_arm(void);
bool keyboard_idle_poll(void);
bool keyboard_take_wake(void);
bool keyboard_matrix_busy(void);

extern const char *KEY_NAMES[];

#endif /* __KEYBOARD_H__ */
