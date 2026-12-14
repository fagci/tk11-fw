#ifndef __RDA5807_H__
#define __RDA5807_H__

#include "type.h"

/* RDA5807M — FM-приёмник 87..108 МГц на общих с клавиатурой линиях
 * KEY_OUT1/KEY_OUT2 (SCL=B9, SDA=B8, оба с внешними подтяжками 10К). */
#define RDA5807_F10_MIN (87u * 100000u)
#define RDA5807_F10_MAX (108u * 100000u)

/* Настроить линии, погасить чип (после сброса МК он мог остаться включён).
 * Возвращает true, если чип ответил ACK. */
bool RDA5807_Init(void);
/* Включить (если нужно), настроить и настроиться на f10 (единицы 10 Гц). */
bool RDA5807_Play(uint32_t f10, bool mute);
/* Питание выключить, выходы в high-Z. */
void RDA5807_Sleep(void);
/* Идёт ли звук: чип включён и не в DMUTE (для гейта AUDIO_PA_EN). */
bool RDA5807_AudioActive(void);
/* Прочитать статус (reg0A/reg0B): ST/STC и RSSI/FM_TRUE. */
bool RDA5807_ReadStatus(uint16_t *reg0a, uint16_t *reg0b);
/* Диагностика: прочитать произвольный регистр (для UART-консоли). */
bool RDA5807_ReadReg(uint8_t reg, uint16_t *value);
/* Диагностика: записать произвольный регистр (для UART-консоли). */
bool RDA5807_WriteReg(uint8_t reg, uint16_t value);
/* RSSI 0..127 или 0xFFFF, если чип не ответил. */
uint16_t RDA5807_Rssi(void);

#endif /* __RDA5807_H__ */
