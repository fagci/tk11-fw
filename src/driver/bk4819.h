#ifndef __BK4819_H__
#define __BK4819_H__

#include "type.h"
#include <stdint.h>

enum BK4819_REGISTER_t {
    BK4819_REG_00 = 0x00U,
    BK4819_REG_01 = 0x01U,
    BK4819_REG_02 = 0x02U,
    BK4819_REG_06 = 0x06U,
    BK4819_REG_07 = 0x07U,
    BK4819_REG_08 = 0x08U,
    BK4819_REG_09 = 0x09U,
    BK4819_REG_0B = 0x0BU,
    BK4819_REG_0C = 0x0CU,
    BK4819_REG_0D = 0x0DU,
    BK4819_REG_0E = 0x0EU,
    BK4819_REG_10 = 0x10U,
    BK4819_REG_11 = 0x11U,
    BK4819_REG_12 = 0x12U,
    BK4819_REG_13 = 0x13U,
    BK4819_REG_14 = 0x14U,
    BK4819_REG_1E = 0x1EU,
    BK4819_REG_1F = 0x1FU,
    BK4819_REG_2A = 0x2AU,
    BK4819_REG_2B = 0x2BU,
    BK4819_REG_2F = 0x2FU,
    BK4819_REG_30 = 0x30U,
    BK4819_REG_31 = 0x31U,
    BK4819_REG_32 = 0x32U,
    BK4819_REG_33 = 0x33U,
    BK4819_REG_36 = 0x36U,
    BK4819_REG_37 = 0x37U,
    BK4819_REG_38 = 0x38U,
    BK4819_REG_39 = 0x39U,
    BK4819_REG_3C = 0x3CU,
    BK4819_REG_3D = 0x3DU,
    BK4819_REG_42 = 0x42U,
    BK4819_REG_43 = 0x43U,
    BK4819_REG_47 = 0x47U,
    BK4819_REG_48 = 0x48U,
    BK4819_REG_49 = 0x49U,
    BK4819_REG_7B = 0x7BU,
    BK4819_REG_7E = 0x7EU,
};

typedef enum BK4819_REGISTER_t BK4819_REGISTER_t;

enum BK4819_GPIO_PIN_t {
    BK4819_GPIO0_PIN28_RX_ENABLE = 0,
    BK4819_GPIO1_PIN29_PA_ENABLE = 1,
    BK4819_GPIO4_PIN32_VHF_LNA = 4,
    BK4819_GPIO3_PIN31_UHF_LNA = 3,
};

typedef enum BK4819_GPIO_PIN_t BK4819_GPIO_PIN_t;

typedef enum {
    MOD_FM,
    MOD_AM,
    MOD_LSB,
    MOD_USB,
    MOD_BYP,
    MOD_RAW,
    MOD_WFM,
} ModulationType;

#define BK4819_REG_30_ENABLE_VCO_CALIB (1U << 15)
#define BK4819_REG_30_DISABLE_VCO_CALIB (0U << 15)
#define BK4819_REG_30_ENABLE_UNKNOWN (1U << 14)
#define BK4819_REG_30_DISABLE_UNKNOWN (0U << 14)
#define BK4819_REG_30_ENABLE_RX_LINK (1U << 10)
#define BK4819_REG_30_DISABLE_RX_LINK (0U << 10)
#define BK4819_REG_30_ENABLE_AF_DAC (1U << 9)
#define BK4819_REG_30_DISABLE_AF_DAC (0U << 9)
#define BK4819_REG_30_ENABLE_DISC_MODE (1U << 8)
#define BK4819_REG_30_DISABLE_DISC_MODE (0U << 8)
#define BK4819_REG_30_ENABLE_PLL_VCO (1U << 4)
#define BK4819_REG_30_DISABLE_PLL_VCO (0U << 4)
#define BK4819_REG_30_ENABLE_PA_GAIN (1U << 3)
#define BK4819_REG_30_DISABLE_PA_GAIN (0U << 3)
#define BK4819_REG_30_ENABLE_MIC_ADC (1U << 2)
#define BK4819_REG_30_DISABLE_MIC_ADC (0U << 2)
#define BK4819_REG_30_ENABLE_TX_DSP (1U << 1)
#define BK4819_REG_30_DISABLE_TX_DSP (0U << 1)
#define BK4819_REG_30_ENABLE_RX_DSP (1U << 0)
#define BK4819_REG_30_DISABLE_RX_DSP (0U << 0)

enum {
    BK4819_AF_MUTE,
    BK4819_AF_FM,
    BK4819_AF_ALAM,
    BK4819_AF_BEEP,
    BK4819_AF_RAW,
    BK4819_AF_USB,
    BK4819_AF_CTCO,
    BK4819_AF_AM,
    BK4819_AF_FSKO,
    BK4819_AF_BYPASS,
};

typedef enum { FILTER_VHF, FILTER_UHF } Filter;

void BK4819_Init(void);
uint16_t BK4819_ReadRegister(BK4819_REGISTER_t reg);
void BK4819_WriteRegister(BK4819_REGISTER_t reg, uint16_t data);
void BK4819_ToggleGpioOut(BK4819_GPIO_PIN_t pin, uint8_t enable);
void BK4819_SetAF(int mode);
void BK4819_RX_TurnOn(void);
void BK4819_SelectFilterEx(Filter filter);
void BK4819_SetFrequency(uint32_t freq);
void BK4819_SetAGC(uint8_t useDefault, uint8_t gainIndex);
void BK4819_Idle(void);
void BK4819_Sleep(void);
void BK4819_SetupPowerAmplifier(uint8_t bias, uint32_t frequency);
void BK4819_TuneTo(uint32_t freq, uint8_t precise);
void BK4819_SetModulation(ModulationType type);
void BK4819_SelectReceiver(uint8_t receiver); /* 0 = A (A10), 1 = B (A11) */

/* Read chip ID (returns 0x4819) */
uint16_t BK4819_ReadChipId(void);

#endif