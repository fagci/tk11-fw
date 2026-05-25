#ifndef __ST7565_H__
#define __ST7565_H__

#include "type.h"
#include <stdbool.h>
#include <stdint.h>

#define LCD_WIDTH 128
#define LCD_HEIGHT 64
#define FRAME_LINES 8

extern uint8_t gFrameBuffer[FRAME_LINES][LCD_WIDTH];
extern bool gLineChanged[FRAME_LINES];
extern bool gRedrawScreen;

void ST7565_Init(void);
void ST7565_Blit(void);
void ST7565_BlitLine(unsigned line);
void ST7565_FillScreen(uint8_t value);
void ST7565_ForceFullRedraw(void);
void ST7565_MarkLineDirty(uint8_t line);
void ST7565_MarkRegionDirty(uint8_t start_line, uint8_t end_line);
void ST7565_SetContrast(uint8_t contrast);
void ST7565_DrawLine(unsigned column, unsigned line, const uint8_t *bitmap,
                     unsigned size);

#endif
