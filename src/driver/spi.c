#include "spi.h"
#include "clk.h"
#include "gpio.h"
#include "spim.h"
#include "systick.h"
#include <stdbool.h>

/* LCD CS on B3 (GPIO), LCD uses SPiM1 (A21 MOSI, A20 CLK) */
#define PIN_LCD_CS   GPIOB3

/* BK4819 CS on C10 (GPIO), uses SPiM1 (A21/A20) */
#define PIN_BK4819_CS GPIOC10

static inline void lcd_cs_lo(void) { GpioClrRegBits(GPIO_B_OUT, PIN_LCD_CS); }
static inline void lcd_cs_hi(void) { GpioSetRegBits(GPIO_B_OUT, PIN_LCD_CS); }

static inline void bk4819_cs_lo(void) { GpioClrRegBits(GPIO_C_OUT, PIN_BK4819_CS); }
static inline void bk4819_cs_hi(void) { GpioSetRegBits(GPIO_C_OUT, PIN_BK4819_CS); }

void SPI_Init(void) {
    ClkModuleEn(SPIM_CLK_EN);
    ClkModuleGateEn(GPIO_CLK_GATE_EN);

    GpioSpimIoConfig(1);

    /* LCD CS as GPIO output */
    GpioClrRegBits(GPIO_B_IE, PIN_LCD_CS);
    GpioSetRegBits(GPIO_B_OE, PIN_LCD_CS);
    lcd_cs_hi();

    /* BK4819 CS as GPIO output on C10 */
    GpioClrRegBits(GPIO_C_IE, PIN_BK4819_CS);
    GpioSetRegBits(GPIO_C_OE, PIN_BK4819_CS);
    bk4819_cs_hi();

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