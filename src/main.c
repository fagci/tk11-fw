#include "type.h"
#include <stdint.h>

#include "cache.h"
#include "clk.h"
#include "driver/bk4819.h"
#include "driver/spi.h"
#include "driver/st7565.h"
#include "driver/systick.h"
#include "gpio.h"
#include "misc.h"
#include "ui/graphics.h"
#include "watchdog.h"

static inline void led_off(void) { GpioClrRegBits(GPIO_A_OUT, GPIOC12); }
static inline void led_on(void) { GpioSetRegBits(GPIO_A_OUT, GPIOC12); }

void HardFault_Handler(void) {
  while (1) {
    led_on();
    delay_ms(200);
    led_off();
    delay_ms(200);
    // __asm__("bkpt #0");
  }
}

void testScan() {
  BK4819_Init();
  BK4819_ToggleGpioOut(BK4819_GPIO0_PIN28_RX_ENABLE, true);
  BK4819_RX_TurnOn();

  BK4819_SetAFC(0);
  BK4819_SetAGC(true, 1);
  BK4819_SetFilterBandwidth(BK4819_FILTER_BW_12k);

  BK4819_SelectFilterEx(FILTER_UHF);

  uint32_t stp = 25 * KHZ;
  uint32_t s = 433 * MHZ;
  uint32_t e = s + stp * LCD_WIDTH;

  uint16_t v[LCD_WIDTH];
  uint16_t peakRssi;
  uint8_t peakX;

  static const int8_t kGrid[] = {-60, -80, -100};

  for (;;) {
    UI_ClearScreen();

    // сканирование + поиск пика
    peakRssi = 0;
    peakX = 0;
    uint8_t i = 0;
    for (uint32_t f = s; f < e; f += stp) {
      BK4819_TuneTo(f, false);
      delay_ms(2);
      v[i] = BK4819_GetRSSI();
      if (v[i] > peakRssi) {
        peakRssi = v[i];
        peakX = i;
      }
      i++;
    }

    // бары
    for (uint8_t x = 0; x < LCD_WIDTH; x++) {
      int16_t dBm = Rssi2DBm(v[x]);
      uint32_t y = ConvertDomain(dBm, -120, -50, LCD_HEIGHT, 8);
      DrawVLine(x, y, LCD_HEIGHT - y, C_FILL);
    }

    // сетка: дашированные линии + подпись слева
    for (uint8_t g = 0; g < ARRAY_SIZE(kGrid); g++) {
      int16_t gy = ConvertDomain(kGrid[g], -120, -50, LCD_HEIGHT, 8);
      for (int16_t gx = 20; gx < LCD_WIDTH; gx += 4)
        DrawHLine(gx, gy, 2, C_INVERT);
      PrintSmall(0, gy, "%d", kGrid[g]); // baseline совпадает с линией
    }

    // пик: уровень и частота
    int16_t peakDBm = Rssi2DBm(peakRssi);
    uint32_t peakFreq = s + (uint32_t)peakX * stp;
    PrintSmallEx(LCD_WIDTH - 1, 14, POS_R, C_FILL, "%ddBm %u.%03uM", peakDBm,
                 peakFreq / MHZ, (peakFreq % MHZ) / KHZ);

    ST7565_Blit();
  }
}

int main(void) {
  WdgDis();
  ClkModuleGateEn(GPIO_CLK_GATE_EN);
  systick_init();
  CacheInit();

  /* LCD backlight on A12 - strong drive (24mA) */
  GpioClrRegBits(GPIO_A_IE, GPIOA12);
  GpioSetRegBits(GPIO_A_OE, GPIOA12);
  GpioClrRegBits(GPIO_A_OUTDS, GPIOA12);
  GpioSetRegBits(GPIO_A_OUT, GPIOA12);

  /* Green LED on C13, Flashlight LED on C14 */
  GpioClrRegBits(GPIO_C_IE, GPIOC13 | GPIOC14);
  GpioSetRegBits(GPIO_C_OE, GPIOC13 | GPIOC14);
  GpioSetRegBits(GPIO_C_OUT, GPIOC13);
  GpioSetRegBits(GPIO_C_OUT, GPIOC14);

  /* ST7565 SPI LCD init */
  ST7565_Init();
  /* Clear screen to black, draw text, then show */
  UI_ClearScreen();
  PrintSmall(0, 7, "Hello TK11!");
  PrintMedium(0, 20, "123.45678");
  PrintBiggestDigitsEx(0, 35, POS_C, C_INVERT, "123");
  ST7565_Blit();

  delay_ms(1000);

  GpioClrRegBits(GPIO_A_IE, GPIOA10 | GPIOA11);
  GpioSetRegBits(GPIO_A_OE, GPIOA10 | GPIOA11);
  GpioSetRegBits(GPIO_A_OUT, GPIOA10 | GPIOA11);

  SPI_Bk4819Init();

  UI_ClearScreen();
  UI_ClearStatus();
  /* BK4819_SelectReceiver(0);
  PrintSmall(0, 16 + 6 * 1, "BK 1: 0x%04X", BK4819_ReadRegister(0x00)); */
  BK4819_SelectReceiver(1);
  PrintSmall(0, 16 + 6 * 2, "BK 2: 0x%04X", BK4819_ReadRegister(0x00));
  ST7565_Blit();

  testScan();

  for (;;) {
    delay_ms(1000);
  }
}
