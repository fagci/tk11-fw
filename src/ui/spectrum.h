#ifndef UI_SPECTRUM_H
#define UI_SPECTRUM_H

#include "../driver/keyboard.h"
#include "graphics.h"
#include "type.h"

typedef struct {
  uint16_t vMin;
  uint16_t vMax;
} VMinMax;

typedef struct {
  uint32_t f; /* 10 Гц */
  uint16_t rssi;
  uint8_t noise;
  uint8_t glitch;
  bool open;
} Measurement;

/* Диапазон обзора: step — индекс в таблице шагов RADIO_StepF10At(). */
typedef struct {
  uint32_t start; /* 10 Гц */
  uint32_t end;   /* 10 Гц */
  uint8_t step;
} SpectrumRange;

typedef enum {
  GRAPH_RSSI,
  GRAPH_NOISE,
  GRAPH_GLITCH,
  GRAPH_COUNT,
} GraphMeasurement;

extern uint8_t SPECTRUM_Y;
extern uint8_t SPECTRUM_H;
extern GraphMeasurement graphMeasurement;

void SP_AddPoint(const Measurement *msm);
void SP_ResetHistory(void);
void SP_Init(SpectrumRange *b);
void SP_Begin(void);
void SP_Render(const SpectrumRange *p, VMinMax v);
void SP_RenderLine(uint16_t value, VMinMax v);
void SP_RenderArrow(uint32_t f);
void SP_ShiftGraph(int16_t n);

VMinMax SP_GetAutoLevel(void);
void SP_SetAutoLevelMinSpan(uint16_t span);

uint16_t SP_GetPointRSSI(uint8_t i);
uint16_t SP_GetPointNoise(uint8_t i);
uint16_t SP_GetPointGlitch(uint8_t i);
uint32_t SP_GetPeakF(void);

uint8_t SP_F2X(uint32_t f);
uint32_t SP_X2F(uint8_t x);
uint32_t CUR_GetF(void);
void CUR_SetF(uint32_t f);

void CUR_Render(void);
bool CUR_Move(bool up);
SpectrumRange CUR_GetRange(SpectrumRange *p, uint32_t step);
void CUR_Reset(void);

#endif /* end of include guard: UI_SPECTRUM_H */
