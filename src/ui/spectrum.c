#include "spectrum.h"

#include "../app/radio.h"
#include "../helper/measurements.h"
#include <string.h>

#define MAX_POINTS LCD_WIDTH

uint8_t SPECTRUM_Y = 8;
uint8_t SPECTRUM_H = 44;
GraphMeasurement graphMeasurement = GRAPH_RSSI;

static uint8_t S_BOTTOM;
static uint16_t rssiHistory[MAX_POINTS] = {0};
static uint8_t noiseHistory[MAX_POINTS] = {0};
static uint8_t glitchHistory[MAX_POINTS] = {0};
static uint8_t filledPoints;
static SpectrumRange *range;
static uint32_t stepF10;

/* fallback-границы в сырых единицах RSSI (≈ -120..-60 dBm) */
#define SP_RSSI_MIN 30
#define SP_RSSI_MAX 200
#define SP_RENDER_STEP 1 /* 1 px на точку: 128 точек на 128 px */

/* RSSI → высота бара в пикселях [0..SPECTRUM_H], прямой линейный маппинг. */
static uint8_t rssi2Y(uint16_t rssi, VMinMax v) {
  if (rssi <= v.vMin)
    return 0;
  if (rssi >= v.vMax)
    return SPECTRUM_H;
  return (uint8_t)((uint32_t)(rssi - v.vMin) * SPECTRUM_H / (v.vMax - v.vMin));
}

/* ──────────────────────────────────────────────────────────────────── */

static void drawTicks(uint8_t y, uint32_t fs, uint32_t fe, uint32_t div,
                      uint8_t h) {
  for (uint32_t f = fs - (fs % div) + div; f < fe; f += div)
    DrawVLine(SP_F2X(f), y, h, C_FILL);
}

static void UI_DrawTicks(uint8_t y, const SpectrumRange *band) {
  uint32_t fs = band->start, fe = band->end, bw = fe - fs;
  for (uint32_t p = 100000000; p >= 10; p /= 10) {
    if (p < bw) {
      drawTicks(y, fs, fe, p / 2, 2);
      drawTicks(y, fs, fe, p, 3);
      return;
    }
  }
}

/* ──────────────────────────────────────────────────────────────────── */

static uint8_t visited[MAX_POINTS / 8 + 1] = {0};
static uint8_t spPrevXc = 0;
static uint32_t spPeakF = 0;
static uint16_t spPeakRssi = 0;
static uint32_t spPeakFDisp = 0;
static uint16_t spPeakRssiDisp = 0;

static VMinMax autoLevel = {SP_RSSI_MIN, SP_RSSI_MAX};

/* Минимальный span в "сырых" единицах текущего канала графика. По умолчанию
 * откалиброван под RSSI (40 ≈ 20 дБ) — для остальных параметров (noise,
 * AGC RSSI, AFC и т.п.) вызывающая сторона выставляет своё значение. */
static uint16_t autoLevelMinSpan = 40;

void SP_SetAutoLevelMinSpan(uint16_t span) {
  autoLevelMinSpan = span ? span : 1;
}

/* Пересчитывается в конце каждого свипа (вызов SP_Begin). */
static void computeAutoLevel(void) {
  if (filledPoints < 2)
    return;

  uint16_t rMin = rssiHistory[0], rMax = rssiHistory[0];
  for (uint8_t i = 1; i < filledPoints; i++) {
    if (rssiHistory[i] < rMin)
      rMin = rssiHistory[i];
    if (rssiHistory[i] > rMax)
      rMax = rssiHistory[i];
  }

  uint16_t span = rMax > rMin ? rMax - rMin : 0;
  if (span < autoLevelMinSpan)
    span = autoLevelMinSpan;

  uint16_t margin = 2 * span / SPECTRUM_H;
  uint16_t vMin = rMin > margin ? rMin - margin : 0;
  autoLevel = (VMinMax){.vMin = vMin, .vMax = vMin + span};
}

VMinMax SP_GetAutoLevel(void) { return autoLevel; }

void SP_ResetHistory(void) {
  filledPoints = 0;
  memset(rssiHistory, 0, sizeof(rssiHistory));
  memset(noiseHistory, 0, sizeof(noiseHistory));
  memset(glitchHistory, 0, sizeof(glitchHistory));
  memset(visited, 0, sizeof(visited));
}

void SP_Begin(void) {
  computeAutoLevel();
  spPrevXc = 0;
  spPeakFDisp = spPeakF;
  spPeakRssiDisp = spPeakRssi;
  spPeakF = 0;
  spPeakRssi = 0;
  memset(visited, 0, sizeof(visited));
}

void SP_Init(SpectrumRange *b) {
  S_BOTTOM = SPECTRUM_Y + SPECTRUM_H;
  range = b;
  stepF10 = RADIO_StepF10At(b->step);
  if (!stepF10)
    stepF10 = 1;
  SP_ResetHistory();
  SP_Begin();
}

/* ──────────────────────────────────────────────────────────────────── */

uint8_t SP_F2X(uint32_t f) {
  if (f <= range->start)
    return 0;
  if (f >= range->end)
    return MAX_POINTS - 1;
  uint32_t delta = f - range->start;
  uint32_t aRange = range->end - range->start;
  return (uint8_t)(((uint64_t)delta * (MAX_POINTS - 1) + aRange / 2) / aRange);
}

uint32_t SP_X2F(uint8_t xi) {
  if (xi >= MAX_POINTS)
    xi = MAX_POINTS - 1;
  uint32_t aRange = range->end - range->start;
  return range->start +
         (uint32_t)(((uint64_t)xi * aRange + (MAX_POINTS - 1) / 2) /
                    (MAX_POINTS - 1));
}

/* ──────────────────────────────────────────────────────────────────── */

void SP_AddPoint(const Measurement *msm) {
  uint8_t xc = SP_F2X(msm->f);
  bool isLast = (msm->f + stepF10 >= range->end);

  int16_t ixs, ixe;
  if (xc == 0) {
    ixs = 0;
    ixe = isLast ? (MAX_POINTS - 1)
                 : (int16_t)(xc + SP_F2X(msm->f + stepF10)) / 2;
  } else if (isLast) {
    ixs = (int16_t)(spPrevXc + xc) / 2 + 1;
    ixe = MAX_POINTS - 1;
  } else {
    ixs = (int16_t)(spPrevXc + xc) / 2 + 1;
    ixe = (int16_t)(xc + SP_F2X(msm->f + stepF10)) / 2;
  }

  if (ixs > xc)
    ixs = xc;
  if (ixe < xc)
    ixe = xc;
  if (ixs < 0)
    ixs = 0;
  if (ixe > MAX_POINTS - 1)
    ixe = MAX_POINTS - 1;

  uint8_t xi = (uint8_t)ixs;
  uint8_t byte = xi >> 3;
  uint8_t mask = 1u << (xi & 7u);

  for (; xi <= (uint8_t)ixe; ++xi) {
    if ((visited[byte] & mask) == 0) {
      rssiHistory[xi] = msm->rssi;
      noiseHistory[xi] = msm->noise;
      glitchHistory[xi] = msm->glitch;
      visited[byte] |= mask;
    } else if (msm->rssi > rssiHistory[xi]) {
      rssiHistory[xi] = msm->rssi;
      noiseHistory[xi] = msm->noise;
      glitchHistory[xi] = msm->glitch;
    }
    mask <<= 1;
    if (!mask) {
      mask = 1;
      ++byte;
    }
  }

  uint8_t end = (uint8_t)ixe + 1;
  if (end > filledPoints)
    filledPoints = end;

  spPrevXc = xc;

  if (msm->rssi > spPeakRssi) {
    spPeakRssi = msm->rssi;
    spPeakF = msm->f;
  }
}

/* ──────────────────────────────────────────────────────────────────── */

static VMinMax SP_GetGraphMinMax(void) {
  switch (graphMeasurement) {
  case GRAPH_NOISE:
    return (VMinMax){.vMin = 0, .vMax = 128};
  case GRAPH_GLITCH:
    return (VMinMax){.vMin = 0, .vMax = 255};
  default:
    return autoLevel;
  }
}

uint32_t SP_GetPeakF(void) { return spPeakFDisp ? spPeakFDisp : spPeakF; }

/* ──────────────────────────────────────────────────────────────────── */

void SP_Render(const SpectrumRange *p, VMinMax v) {
  if (p)
    UI_DrawTicks(S_BOTTOM, p);
  DrawHLine(0, S_BOTTOM, MAX_POINTS, C_FILL);

  if (graphMeasurement == GRAPH_RSSI) {
    for (uint8_t i = 0; i < filledPoints; ++i) {
      uint8_t yVal = rssi2Y(rssiHistory[i], v);
      DrawVLine(i, S_BOTTOM - yVal, yVal, C_FILL);
    }
  } else {
    VMinMax rv = SP_GetGraphMinMax();
    for (uint8_t i = 0; i < filledPoints; ++i) {
      uint16_t val = (graphMeasurement == GRAPH_NOISE) ? noiseHistory[i]
                                                       : glitchHistory[i];
      uint8_t yVal = ConvertDomain(val, rv.vMin, rv.vMax, 0, SPECTRUM_H);
      DrawVLine(i, S_BOTTOM - yVal, yVal, C_FILL);
    }
  }
}

void SP_RenderArrow(uint32_t f) {
  uint8_t cx = SP_F2X(f);
  DrawVLine(cx, SPECTRUM_Y + SPECTRUM_H + 1, 1, C_FILL);
  FillRect(cx - 1, SPECTRUM_Y + SPECTRUM_H + 2, 3, 1, C_FILL);
  FillRect(cx - 2, SPECTRUM_Y + SPECTRUM_H + 3, 5, 1, C_FILL);
}

void SP_RenderLine(uint16_t value, VMinMax v) {
  uint8_t yVal;
  if (graphMeasurement == GRAPH_RSSI) {
    yVal = rssi2Y(value, v);
  } else {
    VMinMax rv = SP_GetGraphMinMax();
    yVal = ConvertDomain(value, rv.vMin, rv.vMax, 0, SPECTRUM_H);
  }
  DrawHLine(0, S_BOTTOM - yVal, filledPoints, C_INVERT);
}

uint16_t SP_GetPointRSSI(uint8_t i) { return rssiHistory[i]; }
uint16_t SP_GetPointNoise(uint8_t i) { return noiseHistory[i]; }
uint16_t SP_GetPointGlitch(uint8_t i) { return glitchHistory[i]; }

static void shiftEx(uint16_t *history, uint16_t n, int16_t shift) {
  if (shift == 0 || (shift >= n) || (shift <= -(int16_t)n))
    return;
  if (shift > 0) {
    memmove(history + shift, history, (n - shift) * sizeof(uint16_t));
    memset(history, 0, shift * sizeof(uint16_t));
  } else {
    uint16_t s = (uint16_t)(-shift);
    memmove(history, history + s, (n - s) * sizeof(uint16_t));
    memset(history + n - s, 0, s * sizeof(uint16_t));
  }
}

void SP_ShiftGraph(int16_t n) { shiftEx(rssiHistory, MAX_POINTS, n); }

/* ──────────────────────────────────────────────────────────────────── */

static uint8_t curX = MAX_POINTS / 2;
static uint8_t curSbWidth = 16;

void CUR_Render(void) {
  /* Стрелка: остриё у верхней границы спектра и тонкая вертикаль вниз. */
  DrawVLine(curX, SPECTRUM_Y + 4, S_BOTTOM - (SPECTRUM_Y + 4), C_INVERT);
  FillRect(curX, SPECTRUM_Y, 1, 1, C_INVERT);
  FillRect(curX - 1, SPECTRUM_Y + 1, 3, 1, C_INVERT);
  FillRect(curX - 2, SPECTRUM_Y + 2, 5, 1, C_INVERT);
  FillRect(curX - 3, SPECTRUM_Y + 3, 7, 1, C_INVERT);
}

bool CUR_Move(bool up) {
  if (up) {
    if (curX + curSbWidth < MAX_POINTS - 4) {
      curX += 4;
      return true;
    }
  } else {
    if (curX - curSbWidth >= 4) {
      curX -= 4;
      return true;
    }
  }
  return false;
}

SpectrumRange CUR_GetRange(SpectrumRange *p, uint32_t step) {
  SpectrumRange r = *p;
  r.start = RoundToStep(SP_X2F(curX - curSbWidth), step);
  r.end = RoundToStep(SP_X2F(curX + curSbWidth), step);
  return r;
}

void CUR_Reset(void) {
  curX = MAX_POINTS / 2;
  curSbWidth = 16;
}

uint32_t CUR_GetF(void) { return SP_X2F(curX); }

void CUR_SetF(uint32_t f) { curX = SP_F2X(f); }
