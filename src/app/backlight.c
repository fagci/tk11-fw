#include "backlight.h"

#include "../driver/debug.h"
#include "../driver/systick.h"
#include "clk.h"
#include "gpio.h"
#include "timer.h"
#include "type.h"

/* A12 = LCD_LED (net SWDIO/LED… нет: LCD_LED). Бит-бенд алиас — один atomic
 * store в ISR без перебора маски, как в spi.c. */
#define GPIO_A_OUT_ADDR 0x40002004u
#define BL_BB(addr, bit)                                                       \
  (*(volatile uint32_t *)(0x42000000u + (((addr) - 0x40000000u) << 5) +        \
                          ((bit) << 2)))
#define BL_A12_BB BL_BB(GPIO_A_OUT_ADDR, 12)

/* 4 фазы по 11 мкс: период 44 мкс → несущая ~22.7 кГц (выше звука). */
#define BL_PHASES 4u
#define BL_STEP_US 11u

/* BL time как в k1-fw: индекс 0..6 → секунды (0 = выключено, 255 = всегда). */
static const uint16_t BL_TIME_SECS[7] = {0, 5, 10, 20, 60, 120, 255};
static const char *const BL_TIME_NAMES[7] = {"Off", "5s", "10s", "20s",
                                             "60s", "120s", "Max"};
static const char *const BL_SQL_NAMES[3] = {"Off", "On", "Open"};

static volatile uint8_t s_phase;
static volatile uint8_t s_duty = 0xFFu; /* 0xFF — ещё ни разу не применено */
static uint8_t s_max = 4u;
static uint8_t s_min = 1u;
static uint8_t s_time = 3u; /* 20 s */
static uint8_t s_sql = 1u;  /* On */

static bool s_on;
static uint16_t s_countdown;  /* тики по 500 мс реального времени */
static uint32_t s_poll_ticks; /* systick-тиков на 500 мс реального времени */
static uint32_t s_next_poll;
static bool s_sql_prev;

void TIMER1_Handler(void) {
  Timer1IntClr();
  uint8_t p = (uint8_t)(s_phase + 1u);
  if (p >= BL_PHASES)
    p = 0;
  s_phase = p;
  BL_A12_BB = (p < s_duty) ? 1u : 0u;
}

static uint32_t irq_save(void) {
  uint32_t p;
  __asm volatile("mrs %0, primask" : "=r"(p));
  __asm volatile("cpsid i");
  return p;
}
static void irq_restore(uint32_t p) {
  __asm volatile("msr primask, %0" ::"r"(p));
}

static void bl_set_duty(uint8_t duty) {
  if (duty > BL_MAX_LEVEL)
    duty = BL_MAX_LEVEL;
  if (duty == s_duty)
    return;
  uint32_t pm = irq_save();
  s_duty = duty;
  s_phase = 0;
  if (duty == 0u || duty >= BL_PHASES) {
    /* Полностью off или on — ШИМ не нужен, таймер стоп (0% нагрузки). */
    BL_A12_BB = (duty >= BL_PHASES) ? 1u : 0u;
    NVIC_DisableIRQ(TMR1_IRQn);
    Timer1Close();
  } else {
    BL_A12_BB = 1u; /* фаза 0 — высокий уровень */
    Timer1IntClr();
    Timer1Set(BL_STEP_US);
    NVIC_EnableIRQ(TMR1_IRQn);
  }
  irq_restore(pm);
}

void BL_Init(void) {
  /* A12 — GPIO-выход; пинмукс SPIM сбивает настройку при init LCD, поэтому
   * звать после ST7565_Init (как раньше ST7565_Backlight). */
  GpioClrRegBits(GPIO_A_IE, GPIOA12);
  GpioSetRegBits(GPIO_A_OE, GPIOA12);
  GpioClrRegBits(GPIO_A_OUTDS, GPIOA12);

  ClkModuleEn(TIMER1_CLK_EN);
  NVIC_SetPriority(TMR1_IRQn, IRQ_PRIO_LOWEST);

  /* systick_ms() на этой плате идёт ВДВОЕ быстрее реального времени (ядро
   * 96 МГц, reload задан под 48 МГц; замерено 2.000). Поэтому 500 мс
   * реального времени = 1000 тиков systick_ms. ClkGetCurrentSysClkFreq()
   * на раннем этапе ненадёжен, поэтому константа. */
  s_poll_ticks = 1000u;
  s_next_poll = systick_ms() + s_poll_ticks;

  s_on = true;
  s_countdown = 0;
  bl_set_duty(s_max);
}

static void bl_restart_timer(void) {
  s_countdown = (uint16_t)(1u + (uint16_t)BL_TIME_SECS[s_time] * 2u);
}

void BL_Activity(void) {
  if (s_time == 0u) {
    BL_TurnOff();
    return;
  }
  s_on = true;
  bl_set_duty(s_max);
  bl_restart_timer();
}

void BL_TurnOff(void) {
  s_on = false;
  s_countdown = 0;
  bl_set_duty(s_min);
}

void BL_Poll(uint32_t now_ms) {
  if ((int32_t)(now_ms - s_next_poll) < 0)
    return;
  s_next_poll = now_ms + s_poll_ticks;
  if (s_countdown) {
    s_countdown--;
    return;
  }
  BL_TurnOff();
}

void BL_OnSquelch(bool open) {
  if (open == s_sql_prev)
    return;
  s_sql_prev = open;
  if (s_sql == 0u)
    return;
  if (open)
    BL_Activity();
  else if (s_sql == 2u)
    BL_TurnOff();
}

uint8_t BL_GetMax(void) { return s_max; }
void BL_SetMax(uint8_t level) {
  if (level > BL_MAX_LEVEL)
    level = BL_MAX_LEVEL;
  s_max = level;
  if (s_on) /* сейчас яркий режим — применяем сразу */
    bl_set_duty(s_max);
}

uint8_t BL_GetMin(void) { return s_min; }
void BL_SetMin(uint8_t level) {
  if (level > BL_MAX_LEVEL)
    level = BL_MAX_LEVEL;
  s_min = level;
  if (!s_on) /* сейчас притушено — применяем сразу */
    bl_set_duty(s_min);
}

uint8_t BL_GetTime(void) { return s_time; }
void BL_SetTime(uint8_t idx) {
  if (idx > 6u)
    idx = 6u;
  s_time = idx;
  /* Применяем сразу: иначе новый BL time действовал бы только со следующего
   * «пробуждения» (нажатия/перезапуска). */
  if (s_time == 0u)
    BL_TurnOff();
  else if (s_on)
    bl_restart_timer();
}
const char *BL_TimeName(uint8_t idx) {
  return idx < 7u ? BL_TIME_NAMES[idx] : "?";
}

uint8_t BL_GetSqlMode(void) { return s_sql; }
void BL_SetSqlMode(uint8_t mode) {
  if (mode > 2u)
    mode = 2u;
  s_sql = mode;
}
const char *BL_SqlModeName(uint8_t mode) {
  return mode < 3u ? BL_SQL_NAMES[mode] : "?";
}

void BL_Print(void) {
  debug_hex("[bl] max/min", ((uint32_t)s_max << 8) | s_min);
  debug_hex("[bl] time/sql", ((uint32_t)s_time << 8) | s_sql);
  debug_hex("[bl] duty/on", ((uint32_t)s_duty << 8) | (s_on ? 1u : 0u));
}
