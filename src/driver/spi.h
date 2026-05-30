#ifndef __SPI_H__
#define __SPI_H__

#include <stdint.h>

typedef enum { SPI_LCD, SPI_BK4819 } SpiChip_t;

void SPI_Init(void);
void SPI_SelectChip(SpiChip_t chip);
void SPI_DeselectAll(void);
void SPI_Write(uint8_t data);
uint8_t SPI_Read(void);

/* BK4819-specific: software 3-wire SPI */
void SPI_Bk4819Init(void);
void SPI_Bk4819Select(uint8_t device);
void SPI_Bk4819Deselect(void);
void SPI_Bk4819Write(uint8_t data);
uint16_t SPI_Bk4819Read(void);
void SPI_Bk4819WriteWord(uint16_t data);

#endif
