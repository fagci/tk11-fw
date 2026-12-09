#include "type.h"
#include "cache.h"
#include "clk.h"
#include "driver/bk4819.h"
#include "driver/debug.h"
#include "driver/keyboard.h"
#include "driver/spi.h"
#include "driver/st7565.h"
#include "driver/systick.h"
#include "gpio.h"
#include "helper/measurements.h"
#include "misc.h"
#include "uart.h"
#include "ui/graphics.h"
#include "watchdog.h"

#define RX0_FREQ (434u * MHZ) /* 434.000 MHz */
#define RX1_FREQ (434u * MHZ) /* 434.000 MHz */
#define RSSI_PERIOD_MS 300

static int16_t g_d0;
static int16_t g_d1;
static bool g_ui_dirty;

static KEY_Code_t g_last_key = KEY_NONE;
static KEY_State_t g_last_event = KEY_EVENT_RELEASE;
static bool g_key_dirty;
static uint32_t g_last_keyboard_ms;

static const char *const KEY_EVENT_NAMES[] = {"PRESS", "RELEASE", "HOLD",
                                              "REPEAT"};

static void on_key(KEY_Code_t key, KEY_State_t event) {
  g_last_key = key;
  g_last_event = event;
  g_key_dirty = true;

  debug_print("[key] ");
  debug_print(KEY_NAMES[key]);
  debug_print(" ");
  debug_println(KEY_EVENT_NAMES[event]);
}

static void keyboard_poll(void) {
  uint32_t now = systick_ms();
  if (now == g_last_keyboard_ms)
    return;
  g_last_keyboard_ms = now;
  keyboard_tick(now);
}

static void wait_keys(uint32_t ms) {
  uint32_t start = systick_ms();
  while ((systick_ms() - start) < ms)
    keyboard_poll();
}

void BUART_Handler(void) {
  BuartIOctl(UART_IOCTL_RXINT_CLR, 0);
  BuartIOctl(UART_IOCTL_TXINT_CLR, 0);
  BuartIOctl(UART_IOCTL_RX_ERR_INT_CLR, 0);
}

static void rx_setup(uint8_t i, uint32_t freq) {
  BK4819_InitReceiver(i); /* выберет i и переинициализирует чип */
  /* GPIO0 у чипов — это 430_RF1/50RC, а не RX enable: ключи диапазона
     (5R_EN, 150_RF*, 430_RF*) выставляет BK4819_SelectFilterEx. */
  BK4819_RX_TurnOn();
  BK4819_SetAFC(0);
  BK4819_SetAGC(true, 1);
  BK4819_SetFilterBandwidth(BK4819_FILTER_BW_12k);
  BK4819_SelectFilterEx(FILTER_UHF); /* оба на 434 МГц */
  BK4819_TuneTo(freq, false);
}

/* Ключи диапазона. Бит n = высокий уровень GPIO n.
 * RX0: 0=430_RF1 2=5R_EN 3=RF_5UC 4=RF_5VC 5=150_RF1 (1=5T_EN не трогаем)
 * RX1: 0=50RC 1=600RC 2=RF_30EN 3=800RC 4=SW/MW 5=150_RF2 6=430_RF2 */
#define BV(n) (1u << (n))
/* UHF: RF_5UC + RF_5VC + 430_RF1 (проверено: без RF_5VC нет приёма). */
#define RX0_UHF (BV(0) | BV(2) | BV(3) | BV(4))
#define RX1_UHF (BV(6))

static void draw_ui(void) {
  UI_ClearStatus();
  UI_ClearScreen();
  PrintSmall(0, 6, "KEY %s %s P%u", KEY_NAMES[g_last_key],
             KEY_EVENT_NAMES[g_last_event], keyboard_ptt_raw());
  PrintSmall(0, 10, "434.000 MHz  UHF");
  PrintMedium(0, 30, "RX0 %d", g_d0);
  PrintMedium(0, 58, "RX1 %d", g_d1);
  ST7565_Blit();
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

  GpioClrRegBits(GPIO_A_IE, GPIOA12);
  GpioSetRegBits(GPIO_A_OE, GPIOA12);
  GpioClrRegBits(GPIO_A_OUTDS, GPIOA12);
  GpioSetRegBits(GPIO_A_OUT, GPIOA12);
  debug_println("[tk11] backlight on");

  /* A10/A11 — GPIO outputs для CS0/CS1 BK-чипов */
  GpioClrRegBits(GPIO_A_IE, GPIOA10 | GPIOA11);
  GpioSetRegBits(GPIO_A_OE, GPIOA10 | GPIOA11);
  GpioSetRegBits(GPIO_A_OUT, GPIOA10 | GPIOA11);
  SPI_Bk4819Init();
  keyboard_init(on_key);

  rx_setup(0, RX0_FREQ);
  debug_println("[tk11] rx0 434.000 MHz UHF ok");
  rx_setup(1, RX1_FREQ);
  debug_println("[tk11] rx1 434.000 MHz UHF ok");

  uint32_t next_rssi = 0;
  g_ui_dirty = true;

  for (;;) {
    keyboard_poll();

    if (g_key_dirty) {
      g_key_dirty = false;
      g_ui_dirty = true;
    }

    uint32_t now = systick_ms();
    if ((int32_t)(now - next_rssi) >= 0) {
      next_rssi = now + RSSI_PERIOD_MS;

      BK4819_SelectReceiver(0);
      BK4819_SetBandGpio(RX0_UHF);
      BK4819_TuneTo(RX0_FREQ, false);
      wait_keys(10);
      g_d0 = Rssi2DBm(BK4819_GetRSSI());

      BK4819_SelectReceiver(1);
      BK4819_SetBandGpio(RX1_UHF);
      BK4819_TuneTo(RX1_FREQ, false);
      wait_keys(10);
      g_d1 = Rssi2DBm(BK4819_GetRSSI());

      g_ui_dirty = true;
    }

    if (g_ui_dirty) {
      g_ui_dirty = false;
      draw_ui();
    }
  }
}
