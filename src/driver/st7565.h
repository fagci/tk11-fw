#ifndef __ST7565_H__
#define __ST7565_H__

#include "type.h"
#include <stdint.h>

#define LCD_WIDTH 128
#define LCD_HEIGHT 64
#define FRAME_LINES 8

extern uint8_t gFrameBuffer[FRAME_LINES][LCD_WIDTH];
extern uint8_t gLineChanged[FRAME_LINES];
extern uint8_t gRedrawScreen;

void ST7565_Init(void);
/* Подсветка: on=true включает (A12 high). По умолчанию выключена. */
void ST7565_Backlight(bool on);
bool ST7565_BacklightToggle(void);
bool ST7565_BacklightState(void);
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
