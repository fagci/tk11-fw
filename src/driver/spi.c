#include "spi.h"
#include "clk.h"
#include "gpio.h"
#include "spim.h"
#include "systick.h"
#include <stdbool.h>

/* LCD CS on B3 (GPIO), LCD uses SPiM1 (A21 MOSI, A20 CLK) */
#define PIN_LCD_CS GPIOB3

/* BK4819 software SPI: CLK=B5, SDA=B4, CS=C9 */
#define PIN_BK4819_CLK  GPIOB5
#define PIN_BK4819_SDA  GPIOB4
#define PIN_BK4819_CS   GPIOC9

#define _delay() __asm volatile("nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n")

static inline void lcd_cs_lo(void) { GpioClrRegBits(GPIO_B_OUT, PIN_LCD_CS); }
static inline void lcd_cs_hi(void) { GpioSetRegBits(GPIO_B_OUT, PIN_LCD_CS); }

static inline void bk4819_clk_lo(void) { GpioClrRegBits(GPIO_B_OUT, PIN_BK4819_CLK); }
static inline void bk4819_clk_hi(void) { GpioSetRegBits(GPIO_B_OUT, PIN_BK4819_CLK); }
static inline void bk4819_sda_wr(bool high) {
    if (high) GpioSetRegBits(GPIO_B_OUT, PIN_BK4819_SDA);
    else GpioClrRegBits(GPIO_B_OUT, PIN_BK4819_SDA);
}
static inline uint8_t bk4819_sda_rd(void) { return (GpioGetReg(GPIO_B_IN) & PIN_BK4819_SDA) ? 1 : 0; }
static inline void bk4819_cs_lo(void) { GpioClrRegBits(GPIO_C_OUT, PIN_BK4819_CS); }
static inline void bk4819_cs_hi(void) { GpioSetRegBits(GPIO_C_OUT, PIN_BK4819_CS); }

static void bk4819_spi_init(void) {
    /* Configure B4 (SDA) and B5 (CLK) as GPIO outputs */
    GpioClrRegBits(GPIO_B_IE, PIN_BK4819_SDA | PIN_BK4819_CLK);
    GpioSetRegBits(GPIO_B_OE, PIN_BK4819_SDA | PIN_BK4819_CLK);
    bk4819_sda_wr(true);
    bk4819_clk_lo();

    /* Configure C9 as CS output */
    GpioClrRegBits(GPIO_C_IE, PIN_BK4819_CS);
    GpioSetRegBits(GPIO_C_OE, PIN_BK4819_CS);
    bk4819_cs_hi();
}

static void bk4819_spi_write_byte(uint8_t data) {
    for (int8_t i = 7; i >= 0; i--) {
        bk4819_sda_wr(data & (1 << i));
        _delay();
        bk4819_clk_hi();
        _delay();
        bk4819_clk_lo();
        _delay();
    }
}

static uint16_t bk4819_spi_read_word(void) {
    uint16_t value = 0;
    /* SDA input for read */
    GpioClrRegBits(GPIO_B_OE, PIN_BK4819_SDA);

    for (int8_t i = 15; i >= 0; i--) {
        bk4819_clk_hi();
        _delay();
        value <<= 1;
        if (bk4819_sda_rd()) value |= 1;
        bk4819_clk_lo();
        _delay();
    }

    /* SDA back to output */
    GpioSetRegBits(GPIO_B_OE, PIN_BK4819_SDA);
    bk4819_sda_wr(true);

    return value;
}

void SPI_Init(void) {
    ClkModuleEn(SPIM_CLK_EN);
    ClkModuleGateEn(GPIO_CLK_GATE_EN);

    /* MOSI=A21, CLK=A20, MISO=A19 */
    GpioSpimIoConfig(1);

    /* LCD CS as GPIO output */
    GpioClrRegBits(GPIO_B_IE, PIN_LCD_CS);
    GpioSetRegBits(GPIO_B_OE, PIN_LCD_CS);
    lcd_cs_hi();

    /* BK4819 software SPI init */
    bk4819_spi_init();

    /* Mode 3 (CPOL=1, CPHA=1), 6 MHz */
    SpiMasterInit(3, SPIM_CLK_DIV_6M);
}

void SPI_SelectChip(SpiChip_t chip) {
    if (chip == SPI_LCD) {
        bk4819_cs_hi();
        lcd_cs_lo();
    } else {
        lcd_cs_hi();
        bk4819_cs_lo();
    }
}

void SPI_DeselectAll(void) {
    lcd_cs_hi();
    bk4819_cs_hi();
}

void SPI_Write(uint8_t data) {
    SpiMasterSendByte(data);
}

uint8_t SPI_Read(void) {
    return SpiMasterRecvByte();
}

/* BK4819 software SPI implementation */
void SPI_Bk4819Init(void) {
    ClkModuleGateEn(GPIO_CLK_GATE_EN);
    bk4819_spi_init();
}

void SPI_Bk4819Select(void) { bk4819_cs_lo(); }

void SPI_Bk4819Deselect(void) {
    bk4819_cs_hi();
    bk4819_sda_wr(true);
    bk4819_clk_lo();
}

void SPI_Bk4819Write(uint8_t data) { bk4819_spi_write_byte(data); }

uint16_t SPI_Bk4819Read(void) { return bk4819_spi_read_word(); }