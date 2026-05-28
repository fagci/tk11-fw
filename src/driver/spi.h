#ifndef __SPI_H__
#define __SPI_H__

#include <stdint.h>

typedef enum {
    SPI_LCD,
    SPI_BK4819
} SpiChip_t;

void SPI_Init(void);
void SPI_SelectChip(SpiChip_t chip);
void SPI_DeselectAll(void);
void SPI_Write(uint8_t data);
uint8_t SPI_Read(void);

/* BK4819-specific wrappers */
static inline void SPI_Bk4819Select(void) { SPI_SelectChip(SPI_BK4819); }
static inline void SPI_Bk4819Deselect(void) { SPI_DeselectAll(); }
static inline void SPI_Bk4819Write(uint8_t data) { SPI_Write(data); }
static inline uint8_t SPI_Bk4819Read(void) { return SPI_Read(); }
static inline void SPI_Bk4819Init(void) { SPI_Init(); }

#endif