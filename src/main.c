#include "app/analyser.h"
#include "app/console.h"
#include "app/backlight.h"
#include "app/fc.h"
#include "app/hfscan.h"
#include "app/loot.h"
#include "app/panorama.h"
#include "app/radio.h"
#include "app/rxled.h"
#include "app/save.h"
#include "app/scan.h"
#include "app/settings.h"
#include "app/test.h"
#include "app/torch.h"
#include "app/vfo.h"
#include "cache.h"
#include "clk.h"
#include "driver/battery.h"
#include "driver/debug.h"
#include "driver/keyboard.h"
#include "driver/power.h"
#include "driver/spi.h"
#include "driver/st7565.h"
#include "driver/systick.h"
#include "gpio.h"
#include "irqs.h"
#include "misc.h"
#include "spi_flash.h"
#include "timer.h"
#include "type.h"
#include "uart.h"
#include "ui/graphics.h"
#include "watchdog.h"

#define RSSI_PERIOD_MS 500
#define CAL_ADDR 0x090000u
#define CAL_LEN 0x11000u
/* Матрица сканируется только пока клавиша нажата; 40 мкс = ~25 кГц,
 * гармоники выше звука. В покое скана нет вообще — ядро спит в WFI. */
#define SCAN_PERIOD_US 40u
/* B9/B8 (I2C RDA) в покое высокие; раз в 10 мс коротко опускаем их, чтобы
 * поймать клавиши этих столбцов (MENU/LEFT/1/2/...). */
#define IDLE_POLL_MS 10u

static bool g_ui_dirty;
static uint32_t g_last_keyboard_ms;
static uint32_t g_last_idle_ms;
static uint32_t g_last_idle_poll_ms;
static volatile bool g_scan_due;
static bool g_scan_timer_on;

void UI_RequestRedraw(void) { g_ui_dirty = true; }

/* Дамп калибровки (0x090000..0x0A0FFF) сырым потоком в отладочный UART.
 * Запуск: удерживать `*` при включении. Принимать: stty -F /dev/ttyUSB0
 * 115200 raw -echo; cat /dev/ttyUSB0 > cal.bin */
static void cal_dump(void) {
  static uint8_t buf[256];
  const uint32_t base = CAL_ADDR;
  const uint32_t len = CAL_LEN;

  SpiFlashInfoInit();
  debug_println("[cal] BEGIN 0x090000 0x11000");
  for (uint32_t off = 0; off < len; off += sizeof(buf)) {
    uint32_t n = len - off;
    if (n > sizeof(buf))
      n = sizeof(buf);
    if (SpiFlashRead(base + off, buf, n) != 0) {
      debug_println("[cal] READ ERR");
      return;
    }
    BuartSend(buf, n);
  }
  debug_println("\r\n[cal] END");
}

static void on_key(KEY_Code_t key, KEY_State_t event) {
  if (event == KEY_EVENT_PRESS)
    BL_Activity();
  if (TEST_Active())
    TEST_HandleKey(key, event);
  else if (HFSCAN_IsActive())
    HFSCAN_HandleKey(key, event);
  else if (LOOT_IsActive())
    LOOT_HandleKey(key, event);
  else if (FC_IsActive())
    FC_HandleKey(key, event);
  else if (ANALYSER_IsActive())
    ANALYSER_HandleKey(key, event);
  else if (SCAN_UiActive())
    SCAN_HandleKey(key, event);
  else
    VFO_HandleKey(key, event);
  g_ui_dirty = true;
}

void TIMER0_Handler(void) {
  Timer0IntClr();
  g_scan_due = true;
}

static void scan_timer_start(void) {
  if (!g_scan_timer_on) {
    ClkModuleEn(TIMER0_CLK_EN);
    NVIC_SetPriority(TMR0_IRQn, IRQ_PRIO_LOWEST);
    NVIC_ClearPendingIRQ(TMR0_IRQn);
    NVIC_EnableIRQ(TMR0_IRQn);
    g_scan_timer_on = true;
  }
  Timer0IntClr();
  Timer0Set(SCAN_PERIOD_US);
}

static void scan_timer_stop(void) {
  if (!g_scan_timer_on)
    return;
  NVIC_DisableIRQ(TMR0_IRQn);
  Timer0Close();
  Timer0IntClr();
  g_scan_timer_on = false;
  g_scan_due = false;
}

void BUART_Handler(void) {
  BuartIOctl(UART_IOCTL_RXINT_CLR, 0);
  BuartIOctl(UART_IOCTL_TXINT_CLR, 0);
  BuartIOctl(UART_IOCTL_RX_ERR_INT_CLR, 0);
}

/* SDK __udelay() считает итерации по loops_per_tick, откалиброванному под
 * 96 МГц. При переходе на 48 МГц его нужно уменьшить вдвое, иначе все
 * __udelay (VCO-калибровка, dwell сканера) станут вдвое длиннее. */
extern uint32_t loops_per_tick;

int main(void) {
  WdgDis();
  /* Ядро/периферия 96 -> 48 МГц: аппаратный делитель системного клока.
   * Делать до systick/UART/SPI/Timer1, чтобы их тайминги считались уже от
   * 48 МГц (BuartInit/Timer1Set/SpiMasterInit берут частоту из Clk-API). */
  if (ClkModuleDivGet() == 1u) {
    ClkModuleDivSet(2u);
    loops_per_tick /= 2u;
  }
  ClkModuleGateEn(GPIO_CLK_GATE_EN);
  systick_init();
  CacheInit();

  debug_init();
  debug_println("");
  debug_println("[tk11] boot: uart up");
  debug_hex("[clk] div", ClkModuleDivGet());
  debug_hex("[clk] mode", ClkCurrentClkModeGet());
  debug_hex("[clk] hz", ClkGetCurrentSysClkFreq());

  ST7565_Init();
  debug_println("[tk11] lcd init ok");

  /* Подсветка (A12) с ШИМ: звать после ST7565_Init (пинмукс SPIM). */
  BL_Init();
  debug_println("[tk11] backlight init");

  /* Фонарь (GPIOC14) по умолчанию погашен. */
  TORCH_Init();
  debug_println("[tk11] torch off");

  /* Зелёный RX_LED (GPIOC13) — индикатор открытого шумодава. */
  RXLED_Init();

  /* AUDIO_PA_EN: GPIO_C11 (pin 48) — включает аудио-усилитель. Стартуем с
   * выключенным PA: radio.c поднимет его, когда реально есть звук. */
  GpioClrRegBits(GPIO_C_IE, GPIOC11);
  GpioSetRegBits(GPIO_C_OE, GPIOC11);
  GpioClrRegBits(GPIO_C_OUTDS, GPIOC11);
  GpioClrRegBits(GPIO_C_OUT, GPIOC11);
  debug_println("[tk11] audio pa off");

  /* A10/A11 — GPIO outputs для CS0/CS1 BK-чипов */
  GpioClrRegBits(GPIO_A_IE, GPIOA10 | GPIOA11);
  GpioSetRegBits(GPIO_A_OE, GPIOA10 | GPIOA11);
  GpioSetRegBits(GPIO_A_OUT, GPIOA10 | GPIOA11);
  SPI_Bk4819Init();
  keyboard_init(on_key);

  /* Диагностика: удерживая `*` при включении, снять дамп калибровки. */
  for (uint8_t i = 0; i < 40; i++) {
    delay_ms(1);
    keyboard_tick(systick_ms());
  }
  if (keyboard_is_pressed(KEY_STAR))
    cal_dump();

  /* UART RX: после keyboard_init(), иначе A24 останется GPIO. */
  CONSOLE_Init();

  /* DPLL -> RC48: экономия на PLL. UART пересчитывается внутри (см.
   * POWER_DpllOff), дальше все модули инициализируются уже на 48 МГц RC. */
  if (POWER_DpllOff())
    debug_println("[clk] dpll off, rc48");
  else
    debug_println("[clk] dpll off failed");

  RADIO_Init();
  /* Настройки и VFO из SPI NOR (A/B-сектора в конце flash). */
  SAVE_Init();
  SETTINGS_Init();
  /* Батарея: калибровка SAR ADC и чтение B25 (после flash-инициализации). */
  BATTERY_Init();
  /* Ярко на старте, затем притухание по BL time (k1-fw). */
  BL_Activity();
  RADIO_Poll();
  debug_println("[tk11] vfo ready");

  g_ui_dirty = true;
  uint32_t next_rssi = systick_ms();
  uint32_t next_batt = systick_ms();
  /* Не 0: абсолютный ноль не гарантирован (ms_ticks — uint32), а сравнение
   * по (int32_t) разности при большом значении даёт «ещё не время». */
  uint32_t next_scan_draw = systick_ms();
  g_last_keyboard_ms = systick_ms();
  g_last_idle_poll_ms = systick_ms();
  g_scan_due = true;

  for (;;) {
    uint32_t now = systick_ms();
    if (keyboard_take_wake()) {
      keyboard_idle_disarm();
      g_scan_due = true;
    }
    if (g_scan_due) {
      g_scan_due = false;
      /* Период 40 мкс считается от момента перезапуска, а не от конца
       * скана: иначе скан растягивается и гармоники уходят в звук. */
      if (g_scan_timer_on) {
        Timer0IntClr();
        Timer0Set(SCAN_PERIOD_US);
      }
      keyboard_idle_disarm();
      keyboard_scan(now);
      if (keyboard_matrix_busy()) {
        if (!g_scan_timer_on)
          scan_timer_start();
      } else {
        scan_timer_stop();
        if (!keyboard_idle_arm()) {
          g_scan_due = true;
          scan_timer_start();
        }
      }
    }
    if (now != g_last_keyboard_ms) {
      g_last_keyboard_ms = now;
      keyboard_ptt(now);
    }
    CONSOLE_Poll();
    SAVE_Poll(now);
    BL_Poll(now);
    /* Батарея (B25): раз в 1 с, перерисовка только при изменении. */
    if ((int32_t)(now - next_batt) >= 0) {
      next_batt = now + 1000u;
      uint16_t prev = gBatteryVoltage;
      BATTERY_Update();
      if (gBatteryVoltage != prev)
        g_ui_dirty = true;
    }
    if (TEST_Active()) {
      TEST_Update();
      if (TEST_TakeDirty())
        g_ui_dirty = true;
    } else if (HFSCAN_IsActive()) {
      HFSCAN_Update();
      if (HFSCAN_TakeDirty())
        g_ui_dirty = true;
    } else if (LOOT_IsActive()) {
      if (RADIO_RssiUpdatesEnabled() && (int32_t)(now - next_rssi) >= 0) {
        next_rssi = now + RSSI_PERIOD_MS;
        RADIO_Poll();
        g_ui_dirty = true;
      }
    } else if (FC_IsActive()) {
      FC_Update();
      if (FC_TakeDirty()) {
        g_ui_dirty = true;
        ST7565_ForceFullRedraw();
      }
    } else if (ANALYSER_IsActive()) {
      ANALYSER_Update();
    } else if (SCAN_UiActive()) {
      SCAN_Update();
      bool redraw = SCAN_TakeDirty();
      now = systick_ms();
      if ((int32_t)(now - next_scan_draw) >= 0) {
        next_scan_draw = now + 500u;
        redraw = true;
      }
      if (redraw) {
        g_ui_dirty = true;
        ST7565_ForceFullRedraw();
      }
    } else {
      if (PANORAMA_Active())
        PANORAMA_Update();
      if (RADIO_RssiUpdatesEnabled() && (int32_t)(now - next_rssi) >= 0) {
        next_rssi = now + RSSI_PERIOD_MS;
        RADIO_Poll();
        g_ui_dirty = true;
      }
    }

    if (g_ui_dirty) {
      g_ui_dirty = false;
      if (TEST_Active())
        TEST_Render();
      else if (HFSCAN_IsActive())
        HFSCAN_Render();
      else if (LOOT_IsActive())
        LOOT_Render();
      else if (FC_IsActive())
        FC_Render();
      else if (ANALYSER_IsActive())
        ANALYSER_Render();
      else if (SCAN_UiActive())
        SCAN_Render();
      else
        VFO_Render();
    }

    /* В покое B9/B8 (I2C RDA) высокие, остальные KEY_OUT низкие; KEY_IN на
     * negedge будят из WFI. Раз в 1 мс перевзводим idle (RDA/SPI могли
     * поднять B5/B4), раз в 10 мс коротко опускаем B9/B8 для клавиш этих
     * столбцов. */
    if (!keyboard_matrix_busy() && now != g_last_idle_ms) {
      g_last_idle_ms = now;
      if (!keyboard_idle_arm()) {
        g_scan_due = true;
        scan_timer_start();
      } else if ((uint32_t)(now - g_last_idle_poll_ms) >= IDLE_POLL_MS) {
        g_last_idle_poll_ms = now;
        if (keyboard_idle_poll()) {
          g_scan_due = true;
          scan_timer_start();
        }
      }
    }
    __WFI();
  }
}
