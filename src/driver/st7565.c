#include "st7565.h"
#include "clk.h"
#include "gpio.h"
#include "spim.h"
#include "systick.h"
#include <string.h>

/* ── Пины ──────────────────────────────────────────────────────────────── */
#define PIN_CS GPIOB3
#define PIN_DC GPIOB2

static inline void CS_Lo(void) { GpioClrRegBits(GPIO_B_OUT, PIN_CS); }
static inline void CS_Hi(void) { GpioSetRegBits(GPIO_B_OUT, PIN_CS); }
static inline void DC_Lo(void) {
  GpioClrRegBits(GPIO_B_OUT, PIN_DC);
} /* команда */
static inline void DC_Hi(void) {
  GpioSetRegBits(GPIO_B_OUT, PIN_DC);
} /* данные  */

/* ── Framebuffer ────────────────────────────────────────────────────────── */
uint8_t gFrameBuffer[FRAME_LINES][LCD_WIDTH];
bool gLineChanged[FRAME_LINES];
bool gRedrawScreen = true;

/* ── Инициализация SPI и GPIO ──────────────────────────────────────────── */
static void spi_init(void) {
  /* тактирование */
  ClkModuleEn(SPIM_CLK_EN);
  ClkModuleGateEn(GPIO_CLK_GATE_EN);

  /* MOSI=A21, CLK=A20, MISO=A19 */
  GpioSpimIoConfig(1);

  /* CS=B3, DC=B2 как выходы */
  GpioClrRegBits(GPIO_B_IE, PIN_CS | PIN_DC);
  GpioSetRegBits(GPIO_B_OE, PIN_CS | PIN_DC);
  CS_Hi();
  DC_Hi();

  /* Mode 3 (CPOL=1, CPHA=1), 6 МГц - adjusted for RC48M */
  SpiMasterInit(3, SPIM_CLK_DIV_6M);
}

static inline void spi_write(uint8_t b) { SpiMasterSendByte(b); }

/* ── Команды ST7565 ─────────────────────────────────────────────────────── */
#define CMD_SOFTWARE_RESET 0xE2
#define CMD_BIAS_1_9 0xA2
#define CMD_COM_NORMAL 0xC0
#define CMD_SEG_REVERSE 0xA1
#define CMD_NORMAL_DISPLAY 0xA6
#define CMD_ALL_PIXEL_ON 0xA5 /* display OFF state: all pixels = 0x00 = white */
#define CMD_ALL_PIXEL_OFF 0xA4 /* normal mode: pixels from framebuffer */
#define CMD_REG_RATIO 0x20 /* | 0..7 */
#define CMD_SET_EV 0x81
#define CMD_POWER 0x28 /* | 0..7 */
#define CMD_START_LINE 0x40
#define CMD_DISPLAY_ON 0xAF
#define CMD_DISPLAY_OFF 0xAE

static void send_cmd(uint8_t cmd) {
  DC_Lo();
  spi_write(cmd);
}

static void send_cmds(const uint8_t *cmds, uint8_t n) {
  DC_Lo();
  for (uint8_t i = 0; i < n; i++)
    spi_write(cmds[i]);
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
    gLineChanged[line] = true;
}

void ST7565_MarkRegionDirty(uint8_t start, uint8_t end) {
  for (uint8_t l = start; l <= end && l < FRAME_LINES; l++)
    gLineChanged[l] = true;
}

void ST7565_ForceFullRedraw(void) {
  memset(gLineChanged, 1, sizeof(gLineChanged));
  gRedrawScreen = true;
}

void ST7565_FillScreen(uint8_t value) {
  memset(gFrameBuffer, value, sizeof(gFrameBuffer));
  ST7565_ForceFullRedraw();
}

void ST7565_Blit(void) {
  bool any = false;
  for (uint8_t l = 0; l < FRAME_LINES; l++)
    if (gLineChanged[l]) {
      any = true;
      break;
    }
  if (!any) {
    gRedrawScreen = false;
    return;
  }

  CS_Lo();
  for (uint8_t l = 0; l < FRAME_LINES; l++) {
    if (gLineChanged[l]) {
      flush_line(l);
      gLineChanged[l] = false;
    }
  }
  CS_Hi();
  gRedrawScreen = false;
}

void ST7565_BlitLine(unsigned line) {
  if (line >= FRAME_LINES || !gLineChanged[line])
    return;
  CS_Lo();
  flush_line(line);
  CS_Hi();
  gLineChanged[line] = false;
}

void ST7565_DrawLine(unsigned column, unsigned line, const uint8_t *bitmap,
                     unsigned size) {
  CS_Lo();
  DC_Lo();
  spi_write(0xB0 | line);
  spi_write(0x10 | (((column + 4) >> 4) & 0x0F));
  spi_write(0x00 | ((column + 4) & 0x0F));
  DC_Hi();
  for (unsigned i = 0; i < size; i++)
    spi_write(bitmap[i]);
  CS_Hi();
}

void ST7565_SetContrast(uint8_t contrast) {
  CS_Lo();
  DC_Lo();
  spi_write(CMD_SET_EV);
  spi_write(23 + contrast);
  CS_Hi();
}

void ST7565_Init(void) {
  spi_init();

  CS_Lo();

  send_cmd(CMD_SOFTWARE_RESET);
  delay_ms(120); /* дисплею нужно время на сброс */

  static const uint8_t init_seq[] = {
      CMD_BIAS_1_9,       CMD_COM_NORMAL,    CMD_SEG_REVERSE,
      CMD_NORMAL_DISPLAY, CMD_ALL_PIXEL_OFF, CMD_REG_RATIO | 4,
  };
  send_cmds(init_seq, sizeof(init_seq));

  /* SET_EV = контраст 63 (максимум для видимого уровня) */
  DC_Lo();
  spi_write(CMD_SET_EV);
  spi_write(26);

  /* включение питания: постепенно */
  spi_write(CMD_POWER | 0x03);
  delay_ms(1);
  spi_write(CMD_POWER | 0x06);
  delay_ms(1);
  spi_write(CMD_POWER | 0x07);
  delay_ms(40); /* стабилизация */

  spi_write(CMD_START_LINE | 0);
  spi_write(CMD_DISPLAY_ON);

  CS_Hi();

  memset(gFrameBuffer, 0, sizeof(gFrameBuffer));
  memset(gLineChanged, 1, sizeof(gLineChanged));
  gRedrawScreen = true;
}
