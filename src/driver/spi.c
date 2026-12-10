#include "spi.h"
#include "clk.h"
#include "gpio.h"
#include "spim.h"
#include "systick.h"
#include "type.h"

/* LCD CS on B3 (GPIO), LCD uses SPIM1 (A21 MOSI, A20 CLK) */
#define PIN_LCD_CS GPIOB3

/* BK4819 software SPI: CLK=B5, SDA=B4, CS0=A10, CS1=A11 */
#define PIN_BK4819_CLK GPIOB5
#define PIN_BK4819_SDA GPIOB4
#define PIN_BK4819_CS0 GPIOA10
#define PIN_BK4819_CS1 GPIOA11

/* AP8048 GPIO: 0x40002000 + reg*4.  Бит-бенд алиас — один atomic store
 * вместо GpioSetRegBits/ClrRegBits (те перебирают все 32 бита маски). */
#define GPIO_B_OUT_ADDR 0x4000202Cu
#define GPIO_A_OUT_ADDR 0x40002004u
#define GPIO_B_IN_ADDR 0x40002028u
#define BB_PERIPH(addr, bit)                                                   \
  (*(volatile uint32_t *)(0x42000000u + (((addr) - 0x40000000u) << 5) +        \
                          ((bit) << 2)))
#define BK_CLK_BB BB_PERIPH(GPIO_B_OUT_ADDR, 5)
#define BK_SDA_BB BB_PERIPH(GPIO_B_OUT_ADDR, 4)
#define BK_CS0_BB BB_PERIPH(GPIO_A_OUT_ADDR, 10)
#define BK_CS1_BB BB_PERIPH(GPIO_A_OUT_ADDR, 11)
#define LCD_CS_BB BB_PERIPH(GPIO_B_OUT_ADDR, 3)

#define _delay()                                                               \
  __asm volatile("nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n"             \
                 "nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n"             \
                 "nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n"             \
                 "nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n"             \
                 "nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n"             \
                 "nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n") /* ~1 us */

#define _delay_bit()                                                           \
  __asm volatile("nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n"             \
                 "nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n"             \
                 "nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n") /* ~0.5 us */

/* --- LCD CS --- */
static inline void lcd_cs_lo(void) { LCD_CS_BB = 0; }
static inline void lcd_cs_hi(void) { LCD_CS_BB = 1; }

/* --- BK4819 CLK/SDA --- */
static inline void bk_clk(bool high) { BK_CLK_BB = high ? 1u : 0u; }
static inline void bk_sda(bool high) { BK_SDA_BB = high ? 1u : 0u; }
static inline uint8_t bk_sda_rd(void) {
  return (*(volatile uint32_t *)GPIO_B_IN_ADDR >> 4) & 1u;
}

/* --- CS0=A10, CS1=A11 --- */
static inline void bk_cs0(bool high) { BK_CS0_BB = high ? 1u : 0u; }
static inline void bk_cs1(bool high) { BK_CS1_BB = high ? 1u : 0u; }

static uint8_t active_cs = 0;

static void bk4819_spi_init(void) {
  /* B4 (SDA), B5 (CLK) — outputs */
  GpioClrRegBits(GPIO_B_IE, PIN_BK4819_SDA | PIN_BK4819_CLK);
  GpioSetRegBits(GPIO_B_OE, PIN_BK4819_SDA | PIN_BK4819_CLK);
  bk_sda(true);
  bk_clk(false);

  /* A10, A11 — CS outputs, оба деассертированы (high) */
  GpioClrRegBits(GPIO_A_IE, PIN_BK4819_CS0 | PIN_BK4819_CS1);
  GpioSetRegBits(GPIO_A_OE, PIN_BK4819_CS0 | PIN_BK4819_CS1);
  bk_cs0(true);
  bk_cs1(true);
}

static void spi_write_byte(uint8_t data) {
  for (uint8_t i = 0; i < 8; i++) {
    bk_sda(data & 0x80);
    _delay_bit();
    bk_clk(true);
    data <<= 1;
    _delay_bit();
    bk_clk(false);
    _delay_bit();
  }
}

static void spi_write_word(uint16_t data) {
  /* ВАЖНО: отдельная 16-битная версия компилировалась в SDA=0 (data
     выбрасывался: не было ветвления по биту 15). Пишем слово двумя байтами
     через проверенный spi_write_byte. */
  spi_write_byte((uint8_t)(data >> 8));
  spi_write_byte((uint8_t)data);
}

static uint16_t spi_read_word(void) {
  uint16_t value = 0;

  GpioClrRegBits(GPIO_B_OE, PIN_BK4819_SDA);
  GpioSetRegBits(GPIO_B_IE, PIN_BK4819_SDA);
  bk_clk(false);
  _delay();
  _delay(); /* пауза после falling команды: tCDV + запас на bus turnaround */

  for (uint8_t i = 0; i < 16; i++) {
    bk_clk(true);
    _delay_bit();
    value <<= 1;
    value |= bk_sda_rd(); /* сэмпл после подъёма CLK (как k1-fw/BK4829) */
    bk_clk(false);
    _delay_bit();
  }

  GpioClrRegBits(GPIO_B_IE, PIN_BK4819_SDA);
  GpioSetRegBits(GPIO_B_OE, PIN_BK4819_SDA);
  bk_sda(true);

  return value;
}

/* ============================================================
 * Публичный API — общий SPI (LCD через SPIM1)
 * ============================================================ */

void SPI_Init(void) {
  ClkModuleEn(SPIM_CLK_EN);
  ClkModuleGateEn(GPIO_CLK_GATE_EN);

  /* MOSI=A21, CLK=A20, MISO=A19 */
  GpioSpimIoConfig(1);

  /* Дисплей рисуется прямо над RF-трактом: 24 мА фронты на 6 МГц давали
   * ВЧ-помеху, которую BK4819 видел как шум/glitch. Слабый драйвер (8 мА)
   * и более низкая частота SPIM сглаживают фронты и снижают помеху. */
  GpioClrRegBits(GPIO_A_OUTDS, GPIOA20 | GPIOA21);

  /* LCD CS как GPIO output */
  GpioClrRegBits(GPIO_B_IE, PIN_LCD_CS);
  GpioSetRegBits(GPIO_B_OE, PIN_LCD_CS);
  lcd_cs_hi();

  bk4819_spi_init();

  /* Mode 3 (CPOL=1, CPHA=1), 1.5 MHz — медленнее фронты, меньше помех */
  SpiMasterInit(3, SPIM_CLK_DIV_1M5);
}

void SPI_SelectChip(SpiChip_t chip) {
  if (chip == SPI_LCD) {
    bk_cs0(true);
    bk_cs1(true);
    lcd_cs_lo();
  } else {
    lcd_cs_hi();
  }
}

void SPI_DeselectAll(void) {
  lcd_cs_hi();
  bk_cs0(true);
  bk_cs1(true);
}

void SPI_Write(uint8_t data) { SpiMasterSendByte(data); }
uint8_t SPI_Read(void) { return SpiMasterRecvByte(); }

/* ============================================================
 * BK4819 software SPI
 * ============================================================ */

void SPI_Bk4819Init(void) {
  ClkModuleGateEn(GPIO_CLK_GATE_EN);
  bk4819_spi_init();
}

/* device: 0 = CS0 (A10), 1 = CS1 (A11) */
void SPI_Bk4819Select(uint8_t device) {
  active_cs = device;
  bk_clk(false);
  _delay();
  if (device == 0)
    bk_cs0(false);
  else
    bk_cs1(false);
  _delay();
}

void SPI_Bk4819Deselect(void) {
  if (active_cs == 0)
    bk_cs0(true);
  else
    bk_cs1(true);
  _delay();
  bk_clk(true);
  bk_sda(true);
}

void SPI_Bk4819Write(uint8_t data) { spi_write_byte(data); }
void SPI_Bk4819WriteWord(uint16_t data) { spi_write_word(data); }
uint16_t SPI_Bk4819Read(void) { return spi_read_word(); }
