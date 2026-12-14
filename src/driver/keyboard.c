#include "keyboard.h"
#include "adc.h"
#include "gpio.h"
#include "irqs.h"

/* Матрица клавиатуры TK11 (см. tk11-v3sch.pdf), проверено на железе:
 *
 * KEY_OUT1..4 — физические столбцы справа налево, активный уровень низкий:
 *   OUT1=B9  правый столбец  # 0 * EXIT (снизу вверх)
 *   OUT2=B8                 9 6 3 >
 *   OUT3=B6                 8 5 2 <
 *   OUT4=B5                 7 4 1 MENU
 *   OUT5=B4  верхний ряд V/M A/B BAND (4-й кнопки нет)
 *
 * KEY_IN1..4 — физические строки снизу вверх, читаются с подтяжкой вверх:
 *   IN1=B20, IN2=B21, IN3=B22, IN4=B26
 *
 * B5/B4 одновременно являются BK4819 CLK/SDA. Пока CS обоих чипов высок,
 * сканирование безопасно; после скана линии возвращаются в высокий уровень
 * (SPI_Bk4819Select сам опускает CLK перед транзакцией).
 */
#define PIN_SCAN_MASK (GPIOB9 | GPIOB8 | GPIOB6 | GPIOB5 | GPIOB4)
#define PIN_READ_MASK (GPIOB20 | GPIOB21 | GPIOB22 | GPIOB26)
#define PIN_PTT GPIOB24
/* Второй PTT (K23) заходит через R144 на тот же PTT-узел, но даёт
 * делитель R43/R144 (~1.05 В) вместо прямого 0 В. */
#define PIN_PTT2 GPIOA24

/* Скан гоняется каждый цикл, чтобы его гармоники ушли выше звука. Но
 * GpioSet/ClrRegBits перебирают все 32 бита маски — это тормоз. Пишем
 * строки напрямую через bit-band (один atomic store на пин). */
#define GPIO_B_OUT_ADDR 0x4000202Cu
#define BB_OUT(bit)                                                            \
  (*(volatile uint32_t *)(0x42000000u +                                        \
                          ((GPIO_B_OUT_ADDR - 0x40000000u) << 5) +             \
                          ((uint32_t)(bit) << 2)))

/* Порядок как scan_pin: OUT1=B9, OUT2=B8, OUT3=B6, OUT4=B5, OUT5=B4. */
static const uint8_t scan_bit[5] = {9, 8, 6, 5, 4};
static const uint32_t read_pin[4] = {GPIOB20, GPIOB21, GPIOB22, GPIOB26};

/* Проверено на железе: OUT1..4 — физические столбцы слева направо,
 * IN1..4 — строки сверху вниз (MENU, 1, 4, 7); OUT5 — верхний ряд
 * A/B,V/M,BAND (A/B и V/M на этой плате перепутаны местами). */
static const KEY_Code_t g_keymap[5][4] = {
    {KEY_MENU, KEY_1, KEY_4, KEY_7},
    {KEY_LEFT, KEY_2, KEY_5, KEY_8},
    {KEY_RIGHT, KEY_3, KEY_6, KEY_9},
    {KEY_EXIT, KEY_STAR, KEY_0, KEY_HASH},
    {KEY_VM, KEY_AB, KEY_BAND, KEY_NONE},
};

/* K21/K22 подключены прямо к KEY_IN1/KEY_IN2 (без строки матрицы). */
static const KEY_Code_t g_side_map[4] = {KEY_SIDE1, KEY_SIDE2, KEY_NONE,
                                         KEY_NONE};

const char *KEY_NAMES[] = {
    [KEY_NONE] = "NONE",   [KEY_MENU] = "MENU", [KEY_LEFT] = "LEFT",
    [KEY_RIGHT] = "RIGHT", [KEY_EXIT] = "EXIT", [KEY_AB] = "A/B",
    [KEY_VM] = "V/M",      [KEY_BAND] = "BAND", [KEY_0] = "0",
    [KEY_1] = "1",         [KEY_2] = "2",       [KEY_3] = "3",
    [KEY_4] = "4",         [KEY_5] = "5",       [KEY_6] = "6",
    [KEY_7] = "7",         [KEY_8] = "8",       [KEY_9] = "9",
    [KEY_STAR] = "*",      [KEY_HASH] = "#",    [KEY_SIDE1] = "SIDE1",
    [KEY_SIDE2] = "SIDE2", [KEY_PTT] = "PTT1",  [KEY_PTT2] = "PTT2",
};

typedef enum {
  STATE_IDLE,
  STATE_DEBOUNCE,
  STATE_PRESSED,
  STATE_HOLD,
  STATE_RELEASE_DEBOUNCE,
} key_state_t;

typedef struct {
  key_state_t state;
  uint32_t timestamp;
  uint32_t repeat_timestamp;
  bool physical_state;
  bool long_fired;
} key_context_t;

/* B24 = ADC channel 7. Прямой PTT даёт ~0 В, PTT через R144 — ~1.05 В,
 * отпущено — ~3.3 В. Используем сырые 12-битные значения (0..4095). */
#define PTT_ADC_DIRECT_MAX 512
#define PTT_ADC_DIV_MAX 2600

static key_context_t g_keys[KEY_COUNT];
static key_event_callback_t g_callback;
static uint16_t g_ptt_raw;
static key_timing_config_t g_timing;
static volatile bool s_key_wake;

static inline void scan_settle(void) {
  /* ~2 мкс: подтяжка 70 мкА поднимает линию за ~1 мкс. Раньше был цикл
   * с volatile-счётчиком (~30 мкс), из-за чего скан шёл всего ~3 кГц и
   * его гармоника была слышна. */
  for (uint32_t i = 0; i < 32; i++)
    __asm volatile("nop");
}

static inline uint32_t read_pressed(void) {
  return ~GpioGetReg(GPIO_B_IN) & PIN_READ_MASK;
}

static uint32_t read_stable(void) {
  uint32_t value = read_pressed();
  for (uint8_t i = 0; i < 3; i++) {
    scan_settle();
    uint32_t next = read_pressed();
    if (next == value)
      return value;
    value = next;
  }
  return value;
}

static inline void scan_lines_all_high(void) {
  for (uint8_t i = 0; i < 5; i++)
    BB_OUT(scan_bit[i]) = 1;
}

static inline void scan_lines_all_low(void) {
  for (uint8_t i = 0; i < 5; i++)
    BB_OUT(scan_bit[i]) = 0;
}

/* В покое B9/B8 (SCL/SDA RDA5807) держим высокими: внешние 10К подтяжки
 * иначе тянут ~0.66 мА. Остальные столбцы низкие. Клавиши столбцов B9/B8
 * не будят по negedge — их ловит короткий импульс keyboard_idle_poll(). */
static inline void scan_lines_idle(void) {
  BB_OUT(scan_bit[1]) = 1; /* SDA high, пока SCL low — без START/STOP */
  BB_OUT(scan_bit[0]) = 1;
  BB_OUT(scan_bit[2]) = 0;
  BB_OUT(scan_bit[3]) = 0;
  BB_OUT(scan_bit[4]) = 0;
}

static KEY_Code_t scan_matrix(void) {
  /* Сначала side-keys: ни одна строка не тянется вниз. */
  scan_lines_all_high();
  uint32_t pressed = read_stable();
  for (uint8_t col = 0; col < 4; col++) {
    if (pressed & read_pin[col])
      return g_side_map[col];
  }

  for (uint8_t row = 0; row < 5; row++) {
    scan_lines_all_high();
    /* OUT2 = I2C SDA (RDA5807), OUT1 = I2C SCL. Чтобы скан не выдал
     * START (SDA вниз при высоком SCL), сначала опускаем SCL. Клавиша
     * столбца OUT1 к этому моменту уже найдена и вернула бы результат. */
    if (row == 1) {
      /* SCL (B9) вниз заметно раньше SDA (B8): иначе на быстрых bit-band
       * записях RDA5807 может увидеть START. */
      BB_OUT(scan_bit[0]) = 0;
      scan_settle();
    }
    BB_OUT(scan_bit[row]) = 0;
    pressed = read_stable();

    for (uint8_t col = 0; col < 4; col++) {
      if (pressed & read_pin[col])
        return g_keymap[row][col];
    }
  }

  scan_lines_all_high();
  return KEY_NONE;
}

static void scan_ptt(bool *ptt, bool *ptt2) {
  uint16_t raw = SarAdcChannelGetValue(ADC_CHANNEL_B24);
  g_ptt_raw = raw;
  /* PTT1 (K23, через делитель) ≈ 1337, PTT2 (прямой ключ) ≈ 11. */
  *ptt = raw >= PTT_ADC_DIRECT_MAX && raw < PTT_ADC_DIV_MAX;
  *ptt2 = raw < PTT_ADC_DIRECT_MAX;
}

static void emit(KEY_Code_t key, KEY_State_t event) {
  if (g_callback)
    g_callback(key, event);
}

static void process_key(KEY_Code_t key, bool pressed, uint32_t now_ms) {
  key_context_t *ctx = &g_keys[key];

  switch (ctx->state) {
  case STATE_IDLE:
    if (pressed) {
      ctx->state = STATE_DEBOUNCE;
      ctx->timestamp = now_ms;
    }
    break;

  case STATE_DEBOUNCE:
    if (!pressed) {
      ctx->state = STATE_IDLE;
    } else if ((now_ms - ctx->timestamp) >= g_timing.debounce_ms) {
      ctx->state = STATE_PRESSED;
      ctx->timestamp = now_ms;
      ctx->long_fired = false;
      emit(key, KEY_EVENT_PRESS);
    }
    break;

  case STATE_PRESSED:
    if (!pressed) {
      ctx->state = STATE_RELEASE_DEBOUNCE;
      ctx->timestamp = now_ms;
    } else if (g_timing.hold_delay_ms > 0 &&
               (now_ms - ctx->timestamp) >= g_timing.hold_delay_ms) {
      ctx->state = STATE_HOLD;
      ctx->long_fired = true;
      ctx->repeat_timestamp = now_ms;
      emit(key, KEY_EVENT_HOLD);
    }
    break;

  case STATE_HOLD:
    if (!pressed) {
      ctx->state = STATE_RELEASE_DEBOUNCE;
      ctx->timestamp = now_ms;
    } else if (g_timing.repeat_enabled &&
               (now_ms - ctx->repeat_timestamp) >= g_timing.repeat_delay_ms) {
      ctx->repeat_timestamp = now_ms;
      emit(key, KEY_EVENT_REPEAT);
    }
    break;

  case STATE_RELEASE_DEBOUNCE:
    if (pressed) {
      ctx->state = STATE_PRESSED;
      ctx->timestamp = now_ms;
    } else if ((now_ms - ctx->timestamp) >= g_timing.debounce_ms) {
      ctx->state = STATE_IDLE;
      if (!ctx->long_fired || key == KEY_PTT)
        emit(key, KEY_EVENT_RELEASE);
      ctx->long_fired = false;
    }
    break;
  }

  ctx->physical_state = pressed;
}

void keyboard_init(key_event_callback_t callback) {
  g_callback = callback;
  g_timing = keyboard_get_default_timing();

  /* KEY_IN — входы с внутренней подтяжкой вверх. */
  GpioClrRegBits(GPIO_B_OE, PIN_READ_MASK);
  GpioSetRegBits(GPIO_B_IE, PIN_READ_MASK);
  GpioClrRegBits(GPIO_B_PU, PIN_READ_MASK);
  GpioClrRegBits(GPIO_B_PD, PIN_READ_MASK);
  GpioSetRegBits(GPIO_B_DS, PIN_READ_MASK); /* сильная подтяжка ~70uA */

  /* PTT: B24 — ADC-канал 7, читаем уровень делителя R43/R144. */
  SarAdcGpioSel(ADC_CHANNEL_B24);

  /* A24/U1_RXD — вернуть пин в GPIO без подтяжки, чтобы не нагружать
   * делитель PTT (второй ключ K23 идёт через R144/R14). */
  GpioBuartRxIoConfig(RESTORE_TO_GENERAL_IO);
  GpioClrRegBits(GPIO_A_OE, PIN_PTT2);
  GpioSetRegBits(GPIO_A_IE, PIN_PTT2);
  GpioSetRegBits(GPIO_A_PU, PIN_PTT2); /* no pull */
  GpioClrRegBits(GPIO_A_PD, PIN_PTT2);

  /* KEY_OUT — выходы, в покое высокий уровень. 8 мА (OUTDS=0): медленнее
   * фронты, меньше ВЧ-помех в RF/аудио (B8/B9 делят шину с I2C RDA5807). */
  GpioClrRegBits(GPIO_B_IE, PIN_SCAN_MASK);
  GpioSetRegBits(GPIO_B_OE, PIN_SCAN_MASK);
  GpioClrRegBits(GPIO_B_OUTDS, PIN_SCAN_MASK);
  scan_lines_all_high();

  /* KEY_IN может будить ядро из WFI: в покое все KEY_OUT прижаты к земле,
   * нажатие любой клавиши тянет соответствующий вход вниз (neg edge). */
  NVIC_SetPriority(GPIO_IRQn, IRQ_PRIO_LOWEST);
  NVIC_ClearPendingIRQ(GPIO_IRQn);
  NVIC_EnableIRQ(GPIO_IRQn);

  for (uint8_t i = 0; i < KEY_COUNT; i++) {
    g_keys[i].state = STATE_IDLE;
    g_keys[i].timestamp = 0;
    g_keys[i].repeat_timestamp = 0;
    g_keys[i].physical_state = false;
    g_keys[i].long_fired = false;
  }
}

key_timing_config_t keyboard_get_default_timing(void) {
  key_timing_config_t config = {
      .debounce_ms = 20,
      .hold_delay_ms = 500,
      .repeat_delay_ms = 60,
      .repeat_enabled = true,
  };
  return config;
}

void keyboard_set_timing(const key_timing_config_t *config) {
  if (config)
    g_timing = *config;
}

void keyboard_scan(uint32_t now_ms) {
  KEY_Code_t matrix_key = scan_matrix();

  for (uint8_t row = 0; row < 5; row++) {
    for (uint8_t col = 0; col < 4; col++) {
      KEY_Code_t key = g_keymap[row][col];
      if (key != KEY_NONE)
        process_key(key, key == matrix_key, now_ms);
    }
  }

  for (uint8_t col = 0; col < 4; col++) {
    KEY_Code_t key = g_side_map[col];
    if (key != KEY_NONE)
      process_key(key, key == matrix_key, now_ms);
  }
}

void keyboard_ptt(uint32_t now_ms) {
  bool ptt, ptt2;
  scan_ptt(&ptt, &ptt2);
  process_key(KEY_PTT, ptt, now_ms);
  process_key(KEY_PTT2, ptt2, now_ms);
}

void keyboard_tick(uint32_t now_ms) {
  keyboard_scan(now_ms);
  keyboard_ptt(now_ms);
}

/* --- WFI: сон до нажатия клавиши --- */

void GPIO_Handler(void) {
  for (uint8_t i = 0; i < 4; i++) {
    GpioIntDis(GPIO_B_INT, read_pin[i]);
    GpioIntClr(GPIO_B_INT, read_pin[i]);
  }
  s_key_wake = true;
}

bool keyboard_take_wake(void) {
  bool wake = s_key_wake;
  s_key_wake = false;
  return wake;
}

void keyboard_idle_disarm(void) {
  for (uint8_t i = 0; i < 4; i++) {
    GpioIntDis(GPIO_B_INT, read_pin[i]);
    GpioIntClr(GPIO_B_INT, read_pin[i]);
  }
}

/* В покое B9/B8 высокие, остальные KEY_OUT низкие; negedge на KEY_IN будит
 * ядро. Возвращает false, если клавиша уже нажата (тогда нужен обычный скан). */
bool keyboard_idle_arm(void) {
  scan_lines_idle();
  scan_settle();
  keyboard_idle_disarm();

  for (uint8_t i = 0; i < 4; i++)
    GpioIntEn(GPIO_B_INT, read_pin[i], GPIO_NEG_EDGE_TRIGGER);

  if (read_pressed() != 0u) {
    keyboard_idle_disarm();
    return false;
  }
  return true;
}

/* Коротко опустить SCL/SDA (сначала SCL, затем SDA — без START), проверить
 * строки и вернуть линии высокими. Так клавиши столбцов B9/B8 ловятся без
 * постоянных 0.66 мА через подтяжки. */
bool keyboard_idle_poll(void) {
  BB_OUT(scan_bit[0]) = 0;
  scan_settle();
  BB_OUT(scan_bit[1]) = 0;
  scan_settle();

  bool pressed = read_pressed() != 0u;

  BB_OUT(scan_bit[1]) = 1;
  scan_settle();
  BB_OUT(scan_bit[0]) = 1;
  return pressed;
}

/* Есть ли активная матричная клавиша/дребезг. PTT сюда не входит: его ADC
 * опрашивается раз в 1 мс и не требует частого скана матрицы. */
bool keyboard_matrix_busy(void) {
  for (uint8_t i = 0; i < KEY_COUNT; i++) {
    if (i == KEY_PTT || i == KEY_PTT2)
      continue;
    if (g_keys[i].state != STATE_IDLE || g_keys[i].physical_state)
      return true;
  }
  return false;
}

uint16_t keyboard_ptt_raw(void) { return g_ptt_raw; }

bool keyboard_is_pressed(KEY_Code_t key) {
  if (key >= KEY_COUNT)
    return false;
  return g_keys[key].physical_state;
}
