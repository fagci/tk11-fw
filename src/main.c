#include "app/analyser.h"
#include "app/console.h"
#include "app/backlight.h"
#include "app/fc.h"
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
#include "driver/spi.h"
#include "driver/st7565.h"
#include "driver/systick.h"
#include "gpio.h"
#include "misc.h"
#include "spi_flash.h"
#include "type.h"
#include "uart.h"
#include "ui/graphics.h"
#include "watchdog.h"

#define RSSI_PERIOD_MS 500
#define CAL_ADDR 0x090000u
#define CAL_LEN 0x11000u

static bool g_ui_dirty;
static uint32_t g_last_keyboard_ms;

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

static void keyboard_poll(void) {
  uint32_t now = systick_ms();
  /* Матрицу сканируем каждый цикл: частота скана уходит в десятки кГц,
   * комбинационные составляющие — выше звука (на 100 Гц был слышен «жжж»).
   * PTT-ADC (SAR) — раз в 1 мс, он тяжёлый. */
  keyboard_scan(now);
  if (now == g_last_keyboard_ms)
    return;
  g_last_keyboard_ms = now;
  keyboard_ptt(now);
}

void BUART_Handler(void) {
  BuartIOctl(UART_IOCTL_RXINT_CLR, 0);
  BuartIOctl(UART_IOCTL_TXINT_CLR, 0);
  BuartIOctl(UART_IOCTL_RX_ERR_INT_CLR, 0);
}

int main(void) {
  WdgDis();
  ClkModuleGateEn(GPIO_CLK_GATE_EN);
  systick_init();
  CacheInit();

  debug_init();
  debug_println("");
  debug_println("[tk11] boot: uart up");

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

  /* AUDIO_PA_EN: GPIO_C11 (pin 48) — включает аудио-усилитель. */
  GpioClrRegBits(GPIO_C_IE, GPIOC11);
  GpioSetRegBits(GPIO_C_OE, GPIOC11);
  GpioClrRegBits(GPIO_C_OUTDS, GPIOC11);
  GpioSetRegBits(GPIO_C_OUT, GPIOC11);
  debug_println("[tk11] audio pa on");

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

  for (;;) {
    keyboard_poll();
    CONSOLE_Poll();

    uint32_t now = systick_ms();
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
        ST7565_ForceFullRedraw();
      }
    }

    if (g_ui_dirty) {
      g_ui_dirty = false;
      if (TEST_Active())
        TEST_Render();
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
  }
}
