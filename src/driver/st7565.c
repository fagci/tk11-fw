#include "st7565.h"
#include "clk.h"
#include "gpio.h"
#include "spi.h"
#include "systick.h"
#include <string.h>

/* ── Пины ──────────────────────────────────────────────────────────────── */
#define PIN_CS GPIOB3
#define PIN_DC GPIOB2

static inline void DC_Lo(void) {
  GpioClrRegBits(GPIO_B_OUT, PIN_DC);
} /* команда */
static inline void DC_Hi(void) {
  GpioSetRegBits(GPIO_B_OUT, PIN_DC);
} /* данные  */

/* ── Framebuffer ────────────────────────────────────────────────────────── */
uint8_t gFrameBuffer[FRAME_LINES][LCD_WIDTH];
uint8_t gLineChanged[FRAME_LINES];
uint8_t gRedrawScreen = TRUE;

/* Копия того, что реально отправлено в LCD: строка не шлётся, если её
 * содержимое не изменилось (иначе экран обновляется вхолостую). */
static uint8_t s_lcd_shadow[FRAME_LINES][LCD_WIDTH];
static bool s_shadow_valid;

/* ── Инициализация GPIO ──────────────────────────────────────────────────── */
static void gpio_init(void) {
  ClkModuleGateEn(GPIO_CLK_GATE_EN);

  /* CS=B3, DC=B2 как выходы */
  GpioClrRegBits(GPIO_B_IE, PIN_CS | PIN_DC);
  GpioSetRegBits(GPIO_B_OE, PIN_CS | PIN_DC);
  GpioSetRegBits(GPIO_B_OUT, PIN_CS);
  GpioSetRegBits(GPIO_B_OUT, PIN_DC);
}

static inline void spi_write(uint8_t b) { SPI_Write(b); }

/* ── Команды ST7565 ─────────────────────────────────────────────────────── */
#define CMD_SOFTWARE_RESET 0xE2
#define CMD_BIAS_1_9 0xA2
#define CMD_COM_NORMAL 0xC0
#define CMD_SEG_REVERSE 0xA1
#define CMD_NORMAL_DISPLAY 0xA6
#define CMD_ALL_PIXEL_ON 0xA5  /* display OFF state: all pixels = 0x00 = white \
                                */
#define CMD_ALL_PIXEL_OFF 0xA4 /* normal mode: pixels from framebuffer */
#define CMD_REG_RATIO 0x20     /* | 0..7 */
#define CMD_SET_EV 0x81
#define CMD_POWER 0x28 /* | 0..7 */
#define CMD_START_LINE 0x40
#define CMD_DISPLAY_ON 0xAF
#define CMD_DISPLAY_OFF 0xAE

static void send_cmd(uint8_t cmd) {
  SPI_SelectChip(SPI_LCD);
  DC_Lo();
  spi_write(cmd);
  SPI_DeselectAll();
}

static void send_cmds(const uint8_t *cmds, uint8_t n) {
  SPI_SelectChip(SPI_LCD);
  DC_Lo();
  for (uint8_t i = 0; i < n; i++)
    spi_write(cmds[i]);
  SPI_DeselectAll();
}

/* ── Отправка строки (CS уже выставлен) ────────────────────────────────── */
static void flush_line(uint8_t line) {
  /* адрес строки и колонки (offset 4 — стандартный для ST7565) */
  DC_Lo();
  spi_write(0xB0 | line);
  spi_write(0x10 | ((4 >> 4) & 0x0F));
  spi_write(0x00 | (4 & 0x0F));

  DC_Hi();
  const uint8_t *src = gFrameBuffer[line];
  for (uint8_t i = 0; i < LCD_WIDTH; i++)
    spi_write(src[i]);
}

/* ── Публичный API ──────────────────────────────────────────────────────── */

void ST7565_MarkLineDirty(uint8_t line) {
  if (line < FRAME_LINES)
    gLineChanged[line] = TRUE;
}

void ST7565_MarkRegionDirty(uint8_t start, uint8_t end) {
  for (uint8_t l = start; l <= end && l < FRAME_LINES; l++)
    gLineChanged[l] = TRUE;
}

void ST7565_ForceFullRedraw(void) {
  memset(gLineChanged, 1, sizeof(gLineChanged));
  gRedrawScreen = TRUE;
  s_shadow_valid = FALSE;
}

void ST7565_FillScreen(uint8_t value) {
  memset(gFrameBuffer, value, sizeof(gFrameBuffer));
  ST7565_ForceFullRedraw();
}

void ST7565_Blit(void) {
  bool send = FALSE;
  for (uint8_t l = 0; l < FRAME_LINES; l++) {
    if (!gLineChanged[l])
      continue;
    if (!s_shadow_valid ||
        memcmp(gFrameBuffer[l], s_lcd_shadow[l], LCD_WIDTH) != 0) {
      send = TRUE;
      break;
    }
  }
  if (!send) {
    memset(gLineChanged, 0, sizeof(gLineChanged));
    gRedrawScreen = FALSE;
    return;
  }

  SPI_SelectChip(SPI_LCD);
  for (uint8_t l = 0; l < FRAME_LINES; l++) {
    if (gLineChanged[l]) {
      if (!s_shadow_valid ||
          memcmp(gFrameBuffer[l], s_lcd_shadow[l], LCD_WIDTH) != 0) {
        flush_line(l);
        memcpy(s_lcd_shadow[l], gFrameBuffer[l], LCD_WIDTH);
      }
      gLineChanged[l] = FALSE;
    }
  }
  SPI_DeselectAll();
  s_shadow_valid = TRUE;
  gRedrawScreen = FALSE;
}

void ST7565_BlitLine(unsigned line) {
  if (line >= FRAME_LINES || !gLineChanged[line])
    return;
  if (s_shadow_valid &&
      memcmp(gFrameBuffer[line], s_lcd_shadow[line], LCD_WIDTH) == 0) {
    gLineChanged[line] = FALSE;
    return;
  }
  SPI_SelectChip(SPI_LCD);
  flush_line(line);
  memcpy(s_lcd_shadow[line], gFrameBuffer[line], LCD_WIDTH);
  SPI_DeselectAll();
  gLineChanged[line] = FALSE;
}

void ST7565_DrawLine(unsigned column, unsigned line, const uint8_t *bitmap,
                     unsigned size) {
  SPI_SelectChip(SPI_LCD);
  DC_Lo();
  spi_write(0xB0 | line);
  spi_write(0x10 | (((column + 4) >> 4) & 0x0F));
  spi_write(0x00 | ((column + 4) & 0x0F));
  DC_Hi();
  for (unsigned i = 0; i < size; i++)
    spi_write(bitmap[i]);
  SPI_DeselectAll();
}

void ST7565_SetContrast(uint8_t contrast) {
  SPI_SelectChip(SPI_LCD);
  DC_Lo();
  spi_write(CMD_SET_EV);
  spi_write(23 + contrast);
  SPI_DeselectAll();
}

void ST7565_Init(void) {
  SPI_Init();
  gpio_init();

  send_cmd(CMD_SOFTWARE_RESET);
  delay_ms(120);

  static const uint8_t init_seq[] = {
      CMD_BIAS_1_9,       CMD_COM_NORMAL,    CMD_SEG_REVERSE,
      CMD_NORMAL_DISPLAY, CMD_ALL_PIXEL_OFF, CMD_REG_RATIO | 4,
  };
  send_cmds(init_seq, sizeof(init_seq));

  /* контраст и питание — всё через send_cmd */
  send_cmd(CMD_SET_EV);
  send_cmd(26);

  send_cmd(CMD_POWER | 0x03);
  delay_ms(1);
  send_cmd(CMD_POWER | 0x06);
  delay_ms(1);
  send_cmd(CMD_POWER | 0x07);
  delay_ms(40);

  send_cmd(CMD_START_LINE | 0);
  send_cmd(CMD_DISPLAY_ON);

  memset(gFrameBuffer, 0, sizeof(gFrameBuffer));
  memset(gLineChanged, 1, sizeof(gLineChanged));
  gRedrawScreen = TRUE;

  ST7565_SetContrast(10);
}

/* Подсветка на A12: пинмукс SPIM сбивает настройку, поэтому каждый раз
 * заново переводим пин в GPIO-выход. */
static bool s_backlight;

void ST7565_Backlight(bool on) {
  GpioClrRegBits(GPIO_A_IE, GPIOA12);
  GpioSetRegBits(GPIO_A_OE, GPIOA12);
  GpioClrRegBits(GPIO_A_OUTDS, GPIOA12);
  if (on)
    GpioSetRegBits(GPIO_A_OUT, GPIOA12);
  else
    GpioClrRegBits(GPIO_A_OUT, GPIOA12);
  s_backlight = on;
}

bool ST7565_BacklightToggle(void) {
  ST7565_Backlight(!s_backlight);
  return s_backlight;
}

bool ST7565_BacklightState(void) { return s_backlight; }
