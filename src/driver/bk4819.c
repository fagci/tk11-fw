#include "bk4819.h"
#include "spi.h"
#include "gpio.h"
#include "systick.h"

static uint16_t reg30state = 0xffff;

uint16_t BK4819_ReadRegister(BK4819_REGISTER_t reg) {
    if (reg == BK4819_REG_30 && reg30state != 0xffff) return reg30state;
    SPI_Bk4819Select();
    delay_ms(1);
    SPI_Bk4819Write(reg | 0x80);
    uint16_t value = 0;
    for (int8_t i = 15; i >= 0; i--) {
        value <<= 1;
        value |= SPI_Bk4819Read();
    }
    SPI_Bk4819Deselect();
    return value;
}

void BK4819_WriteRegister(BK4819_REGISTER_t reg, uint16_t data) {
    if (reg == BK4819_REG_30) reg30state = data;
    SPI_Bk4819Select();
    delay_ms(1);
    SPI_Bk4819Write(reg);
    SPI_Bk4819Write(data >> 8);
    SPI_Bk4819Write(data & 0xFF);
    SPI_Bk4819Deselect();
}

static uint16_t gGpioOutState = 0x9000;

void BK4819_ToggleGpioOut(BK4819_GPIO_PIN_t pin, uint8_t enable) {
    const uint16_t pin_bit = 0x40U >> pin;
    if (enable) gGpioOutState |= pin_bit;
    else gGpioOutState &= ~pin_bit;
    BK4819_WriteRegister(BK4819_REG_33, gGpioOutState);
}

void BK4819_SetAF(int mode) {
    BK4819_WriteRegister(BK4819_REG_47, 0x6040 | (mode << 8));
}

void BK4819_Idle(void) { BK4819_WriteRegister(BK4819_REG_30, 0x0000); }

void BK4819_Sleep(void) {
    BK4819_Idle();
    BK4819_WriteRegister(BK4819_REG_37, 0x1D00);
}

void BK4819_RX_TurnOn(void) {
    BK4819_WriteRegister(BK4819_REG_36, 0x0000);
    BK4819_WriteRegister(BK4819_REG_37, 0x1F0F);
    BK4819_WriteRegister(BK4819_REG_30, 0x0200);
    BK4819_WriteRegister(BK4819_REG_30,
                         BK4819_REG_30_ENABLE_VCO_CALIB | BK4819_REG_30_DISABLE_UNKNOWN |
                         BK4819_REG_30_ENABLE_RX_LINK | BK4819_REG_30_ENABLE_AF_DAC |
                         BK4819_REG_30_ENABLE_DISC_MODE | BK4819_REG_30_ENABLE_PLL_VCO |
                         BK4819_REG_30_DISABLE_PA_GAIN | BK4819_REG_30_DISABLE_MIC_ADC |
                         BK4819_REG_30_DISABLE_TX_DSP | BK4819_REG_30_ENABLE_RX_DSP);
}

void BK4819_SelectFilterEx(Filter filter) {
    const uint16_t PIN_BIT_VHF = 0x40U >> BK4819_GPIO4_PIN32_VHF_LNA;
    const uint16_t PIN_BIT_UHF = 0x40U >> BK4819_GPIO3_PIN31_UHF_LNA;
    if (filter == FILTER_VHF) gGpioOutState |= PIN_BIT_VHF;
    else gGpioOutState &= ~PIN_BIT_VHF;
    if (filter == FILTER_UHF) gGpioOutState |= PIN_BIT_UHF;
    else gGpioOutState &= ~PIN_BIT_UHF;
    BK4819_WriteRegister(BK4819_REG_33, gGpioOutState);
}

void BK4819_SetupPowerAmplifier(uint8_t bias, uint32_t frequency) {
    uint8_t gain = (frequency < 28000000) ? 0x08 : 0x22;
    BK4819_WriteRegister(BK4819_REG_36, (bias << 8) | 0x80U | gain);
}

void BK4819_SetFrequency(uint32_t freq) {
    static uint16_t prev_low = 0, prev_high = 0;
    uint16_t low = freq & 0xFFFF, high = (freq >> 16) & 0xFFFF;
    if (low != prev_low) { BK4819_WriteRegister(BK4819_REG_38, low); prev_low = low; }
    if (high != prev_high) { BK4819_WriteRegister(BK4819_REG_39, high); prev_high = high; }
}

void BK4819_SetAGC(uint8_t useDefault, uint8_t gainIndex) {
    (void)useDefault;
    const uint8_t enableAgc = (gainIndex == 0);
    uint16_t regVal = BK4819_ReadRegister(BK4819_REG_7E);
    BK4819_WriteRegister(BK4819_REG_7E,
                         (regVal & ~(1 << 15) & ~(0b111 << 12)) |
                             (!enableAgc << 15) | (3u << 12) | (5u << 3) | (6u << 0));
    if (enableAgc) BK4819_WriteRegister(BK4819_REG_13, 0x03BE);
    BK4819_WriteRegister(0x12, (3u << 8) | (3u << 5) | (3u << 3) | (4u << 0));
    BK4819_WriteRegister(0x11, (2u << 8) | (3u << 5) | (3u << 3) | (3u << 0));
    BK4819_WriteRegister(0x10, (0u << 8) | (3u << 5) | (3u << 3) | (2u << 0));
    BK4819_WriteRegister(0x14, (0u << 8) | (0u << 5) | (3u << 3) | (1u << 0));
    BK4819_WriteRegister(0x49, (0 << 14) | (84 << 7) | (56 << 0));
    BK4819_WriteRegister(0x7B, 0x8420);
}

typedef enum { XTAL_0_13M, XTAL_1_19_2M, XTAL_2_26M, XTAL_3_38_4M } XtalMode;

void BK4819_XtalSet(XtalMode mode) {
    uint16_t ifset = 0x2AAB, xtal = 20360;
    if (mode == XTAL_0_13M) { xtal = 20232; ifset = 0x3555; }
    else if (mode == XTAL_3_38_4M) { xtal = 20424; ifset = 0x271C; }
    BK4819_WriteRegister(0x3C, xtal);
    BK4819_WriteRegister(0x3D, ifset);
}

void BK4819_SetModulation(ModulationType type) {
    static const uint16_t MOD_TYPE_REG47_VALUES[] = {
        [MOD_FM] = 0x00, [MOD_AM] = 0x00, [MOD_LSB] = 0x08,
        [MOD_USB] = 0x08, [MOD_BYP] = 0x04, [MOD_RAW] = 0x05, [MOD_WFM] = 0x00,
    };
    BK4819_SetAF(MOD_TYPE_REG47_VALUES[type]);
    uint8_t isSsb = (type == MOD_LSB || type == MOD_USB);
    if (type == MOD_WFM) BK4819_XtalSet(XTAL_0_13M);
    else if (isSsb) { BK4819_XtalSet(XTAL_3_38_4M); BK4819_WriteRegister(0x43, 0x347C); }
    else BK4819_XtalSet(XTAL_2_26M);
    if (type == MOD_AM) {
        BK4819_WriteRegister(0x31, BK4819_ReadRegister(0x31) | 1);
        BK4819_WriteRegister(0x42, 0x6F5C);
        BK4819_WriteRegister(0x2A, 0x7434);
        BK4819_WriteRegister(0x2B, 0x600);
        BK4819_WriteRegister(0x2F, 0x9990);
    } else {
        BK4819_WriteRegister(0x31, BK4819_ReadRegister(0x31) & 0xFFFE);
        BK4819_WriteRegister(0x42, 0x6B5A);
        BK4819_WriteRegister(0x2A, 0x7400);
        BK4819_WriteRegister(0x2B, 0);
        BK4819_WriteRegister(0x2F, 0x9890);
    }
}

void BK4819_TuneTo(uint32_t freq, uint8_t precise) {
    BK4819_SetFrequency(freq);
    uint16_t reg = BK4819_ReadRegister(BK4819_REG_30);
    if (precise) BK4819_WriteRegister(BK4819_REG_30, 0x0200);
    else BK4819_WriteRegister(BK4819_REG_30, reg & ~BK4819_REG_30_ENABLE_VCO_CALIB);
    BK4819_WriteRegister(BK4819_REG_30, reg);
}

void BK4819_SelectReceiver(uint8_t receiver) {
    if (receiver == 0) {
        GpioSetRegBits(GPIO_A_OUT, GPIOA10);
        GpioClrRegBits(GPIO_A_OUT, GPIOA11);
        GpioSetRegBits(GPIO_C_OUT, GPIOC11);
    } else {
        GpioClrRegBits(GPIO_A_OUT, GPIOA10);
        GpioSetRegBits(GPIO_A_OUT, GPIOA11);
        GpioClrRegBits(GPIO_C_OUT, GPIOC11);
    }
}

static uint8_t isInitialized = 0;

void BK4819_Init(void) {
    if (isInitialized) return;
    SPI_Bk4819Init();
    GpioClrRegBits(GPIO_A_IE, GPIOA10 | GPIOA11);
    GpioSetRegBits(GPIO_A_OE, GPIOA10 | GPIOA11);
    GpioSetRegBits(GPIO_C_OE, GPIOC11);
    GpioClrRegBits(GPIO_C_IE, GPIOC11);
    GpioSetRegBits(GPIO_A_OUT, GPIOA10);
    GpioClrRegBits(GPIO_A_OUT, GPIOA11);
    gGpioOutState = 0x9000;
    BK4819_WriteRegister(BK4819_REG_33, gGpioOutState);
    BK4819_WriteRegister(BK4819_REG_00, 0x8000);
    BK4819_WriteRegister(BK4819_REG_00, 0x0000);
    BK4819_WriteRegister(BK4819_REG_37, 0x1D0F);
    BK4819_WriteRegister(BK4819_REG_1E, 0x4c58);
    BK4819_WriteRegister(BK4819_REG_1F, 0x5454);
    BK4819_WriteRegister(0x48, (11u << 12) | (58 << 4) | (8 << 0));
    isInitialized = 1;
}

uint16_t BK4819_ReadChipId(void) { return BK4819_ReadRegister(BK4819_REG_01); }
