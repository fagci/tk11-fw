#include "rda5807.h"

#include "gpio.h"
#include "systick.h"

/* Шина I2C на KEY_OUT1/KEY_OUT2, общих с матрицей клавиатуры:
 *   SCL = B9, SDA = B8. Внешние подтяжки 10К на плате есть, поэтому SDA
 *   отпускаем в high-Z на ACK/чтении. */
#define PIN_RDA_SCL GPIOB9
#define PIN_RDA_SDA GPIOB8

/* AP8048: GPIO 0x40002000 + reg*4. Бит-бенд — один atomic store. */
#define GPIO_B_OUT_ADDR 0x4000202Cu
#define GPIO_B_IN_ADDR 0x40002028u
#define GPIO_B_IE_ADDR 0x40002030u
#define GPIO_B_OE_ADDR 0x40002034u
#define BB_PERIPH(addr, bit)                                                   \
  (*(volatile uint32_t *)(0x42000000u + (((addr) - 0x40000000u) << 5) +        \
                          ((bit) << 2)))

#define SCL_OUT_BB BB_PERIPH(GPIO_B_OUT_ADDR, 9)
#define SDA_OUT_BB BB_PERIPH(GPIO_B_OUT_ADDR, 8)
#define SDA_IE_BB BB_PERIPH(GPIO_B_IE_ADDR, 8)
#define SDA_OE_BB BB_PERIPH(GPIO_B_OE_ADDR, 8)

#define RDA_ADDR_W 0x22u /* 0x11 << 1: индексный доступ (reg + 16-bit) */

/* Регистры RDA5807M. */
#define RDA_REG_CTRL 0x02u
#define RDA_REG_TUNE 0x03u
#define RDA_REG_VOL 0x05u

/* init из стока (RDA5807N/M, ID 0x5808): пассивный кварц 32.768 кГц,
 * band 0 (87..108 МГц), 100 кГц, без RDS. */
#define RDA_CTRL_ON 0xC001u
/* Mute через DMUTE (bit14=0), а не через volume=0: volume=0 переводит
 * выходы LOUT/ROUT в HiZ, и суммирующая точка VOL (RDA + AF BK4819)
 * остаётся без смещения — появляется писк/возня. DHIZ(bit15)=1 и
 * ENABLE(bit0)=1 сохраняем, выходы остаются наведёнными. */
#define RDA_CTRL_MUTE 0x8001u
/* Принудительный моно (bit13). На этом RDA стерео-поднесущая 38 кГц при
 * низкой частоте DSP заворачивается в звук ~2 кГц — на станции слышен писк.
 * Моно убирает L-R/поднесущую. */
#define RDA_CTRL_MONO 0x2000u
#define RDA_VOL_ON 0xC6ADu

static const uint16_t rda_init_n[] = {
    0x03, 0x0000, 0x04, 0x0400, 0x05, 0xC6AD, 0x06, 0x6000, 0x07, 0x4216,
    0x09, 0x0000, 0x12, 0x2A11, 0x13, 0xB042, 0x14, 0x2A11, 0x15, 0xB831,
    0x16, 0xC000, 0x17, 0x2A91, 0x18, 0x9400, 0x1B, 0xF7CF, 0x1C, 0x2ADC,
    0x1D, 0x806F, 0x25, 0x0E1C,
};

static bool s_powered;
/* Текущее состояние mute (DMUTE): нужно для гейта AUDIO_PA_EN. */
static bool s_muted = true;
/* Последний выставленный канал: TUNE (REG_03) шлём только при смене канала.
 * Иначе каждый radio_apply() (шумодав/фильтр/смена VFO) заново лочит PLL —
 * слышно приглушение и AGC-рампу на той же частоте. */
static uint16_t s_last_ch = 0xFFFFu;

static void i2c_delay(void) {
  /* ~2 us при 48 МГц: ~250 кГц, с запасом для 10К подтяжек. */
  for (volatile uint8_t i = 0; i < 32u; i++)
    __asm volatile("nop");
}

static inline void scl_high(void) { SCL_OUT_BB = 1; }
static inline void scl_low(void) { SCL_OUT_BB = 0; }

static inline void sda_low(void) {
  SDA_IE_BB = 0;
  SDA_OUT_BB = 0;
  SDA_OE_BB = 1;
}

static inline void sda_release(void) {
  SDA_OE_BB = 0;
  SDA_OUT_BB = 1;
  SDA_IE_BB = 1;
}

static inline uint8_t sda_read(void) {
  return (uint8_t)((*(volatile uint32_t *)GPIO_B_IN_ADDR >> 8) & 1u);
}

/* Вернуть обе линии клавиатуре: outputs high (так их держит keyboard.c). */
static void bus_release(void) {
  scl_high();
  SDA_IE_BB = 0;
  SDA_OUT_BB = 1;
  SDA_OE_BB = 1;
}

static void i2c_start(void) {
  sda_release();
  scl_high();
  i2c_delay();
  sda_low();
  i2c_delay();
  scl_low();
  i2c_delay();
}

static void i2c_stop(void) {
  sda_low();
  i2c_delay();
  scl_high();
  i2c_delay();
  sda_release();
  i2c_delay();
}

static bool i2c_write(uint8_t data) {
  for (uint8_t i = 0; i < 8u; i++) {
    if (data & 0x80u)
      sda_release();
    else
      sda_low();
    data <<= 1;
    i2c_delay();
    scl_high();
    i2c_delay();
    scl_low();
    i2c_delay();
  }

  sda_release();
  i2c_delay();
  scl_high();
  i2c_delay();
  bool ack = (sda_read() == 0u);
  scl_low();
  i2c_delay();
  return ack;
}

static uint8_t i2c_read(bool ack) {
  uint8_t value = 0;
  sda_release();
  for (uint8_t i = 0; i < 8u; i++) {
    i2c_delay();
    scl_high();
    i2c_delay();
    value = (uint8_t)((value << 1) | sda_read());
    scl_low();
    i2c_delay();
  }
  if (ack)
    sda_low();
  else
    sda_release();
  i2c_delay();
  scl_high();
  i2c_delay();
  scl_low();
  i2c_delay();
  sda_release();
  return value;
}

static bool rda_write(uint8_t reg, uint16_t value) {
  i2c_start();
  bool ok = i2c_write(RDA_ADDR_W);
  ok &= i2c_write(reg);
  ok &= i2c_write((uint8_t)(value >> 8));
  ok &= i2c_write((uint8_t)value);
  i2c_stop();
  bus_release();
  return ok;
}

bool RDA5807_Init(void) {
  /* Линии — outputs high (как их оставляет keyboard_init). */
  GpioClrRegBits(GPIO_B_IE, PIN_RDA_SCL | PIN_RDA_SDA);
  GpioSetRegBits(GPIO_B_OE, PIN_RDA_SCL | PIN_RDA_SDA);
  bus_release();

  s_powered = false;
  s_muted = true;
  s_last_ch = 0xFFFFu;
  /* После сброса МК чип мог остаться включённым — гасим. */
  return rda_write(RDA_REG_CTRL, 0x0000u);
}

void RDA5807_Sleep(void) {
  /* Пишем всегда: чип мог остаться включённым после сброса МК или прямого
   * теста из UART-консоли. */
  rda_write(RDA_REG_CTRL, 0x0000u);
  s_powered = false;
  s_muted = true;
  s_last_ch = 0xFFFFu;
  bus_release();
}

static uint16_t rda_channel(uint32_t f10) {
  /* band 0: f = 87.0 МГц + CHAN * 100 кГц */
  uint32_t ch = f10 / 10000u;
  ch = ch > 870u ? ch - 870u : 0u;
  if (ch > 210u)
    ch = 210u;
  return (uint16_t)ch;
}

bool RDA5807_Play(uint32_t f10, bool mute) {
  if (!s_powered) {
    /* Как в стоке: soft reset, затем пассивный кварц 32.768 кГц. */
    if (!rda_write(RDA_REG_CTRL, 0x0002u))
      return false;
    delay_ms(60);
    if (!rda_write(RDA_REG_CTRL, RDA_CTRL_ON))
      return false;
    delay_ms(600);
    for (uint8_t i = 0; i < sizeof(rda_init_n) / sizeof(rda_init_n[0]);
         i += 2u)
      rda_write((uint8_t)rda_init_n[i], rda_init_n[i + 1u]);
    s_powered = true;
  }

  uint16_t ch = rda_channel(f10);
  if (ch != s_last_ch) {
    s_last_ch = ch;
    if (!rda_write(RDA_REG_TUNE, (uint16_t)((ch << 6) | 0x10u)))
      return false;
  }

  /* Громкость не трогаем (volume 0 → HiZ); глушим битом DMUTE.
   * Моно форсируем всегда — иначе на станции свистит поднесущая. */
  rda_write(RDA_REG_VOL, RDA_VOL_ON);
  rda_write(RDA_REG_CTRL,
            (uint16_t)((mute ? RDA_CTRL_MUTE : RDA_CTRL_ON) | RDA_CTRL_MONO));
  s_muted = mute;
  return true;
}

bool RDA5807_AudioActive(void) { return s_powered && !s_muted; }

static bool rda_read_reg(uint8_t reg, uint16_t *value) {
  i2c_start();
  bool ok = i2c_write(0x22u); /* 0x11 << 1: индексный доступ */
  ok &= i2c_write(reg);
  i2c_start(); /* repeated start */
  ok &= i2c_write(0x23u);
  uint16_t v = 0;
  if (ok) {
    v = (uint16_t)((uint16_t)i2c_read(true) << 8);
    v |= i2c_read(false);
  }
  i2c_stop();
  bus_release();
  if (value)
    *value = v;
  return ok;
}

bool RDA5807_ReadStatus(uint16_t *reg0a, uint16_t *reg0b) {
  if (!s_powered)
    return false;
  uint16_t a = 0, b = 0;
  bool ok = rda_read_reg(0x0Au, &a);
  ok &= rda_read_reg(0x0Bu, &b);
  if (reg0a)
    *reg0a = a;
  if (reg0b)
    *reg0b = b;
  return ok;
}

bool RDA5807_ReadReg(uint8_t reg, uint16_t *value) {
  return s_powered && rda_read_reg(reg, value);
}

bool RDA5807_WriteReg(uint8_t reg, uint16_t value) {
  return s_powered && rda_write(reg, value);
}

uint16_t RDA5807_Rssi(void) {
  uint16_t b;
  if (!RDA5807_ReadStatus(NULL, &b))
    return 0xFFFFu;
  return (uint16_t)((b >> 9) & 0x7Fu);
}
