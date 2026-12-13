#ifndef APP_PANORAMA_H
#define APP_PANORAMA_H

#include "type.h"

/* Панорама вокруг центра активного VFO: неактивный тракт перебирает
 * 64 точки (±32 шага активного VFO), активный продолжает принимать. */
#define PANORAMA_POINTS 64u

bool PANORAMA_Start(void);
void PANORAMA_Stop(void);
bool PANORAMA_Active(void);

/* Режим стрелки: спектр стоит на месте, LEFT/RIGHT двигают стрелку по
 * точкам (шаг = текущий шаг активного VFO) и настраивают на неё VFO. */
void PANORAMA_ToggleArrow(void);
bool PANORAMA_ArrowMode(void);
uint8_t PANORAMA_Cursor(void);
bool PANORAMA_MoveArrow(int8_t dir);

/* Один шаг перебора за вызов; вызывать из основного цикла в режиме VFO. */
void PANORAMA_Update(void);

uint16_t PANORAMA_Point(uint8_t i);
/* Полуширина обзора в единицах 10 Гц (32 шага). */
uint32_t PANORAMA_HalfSpan(void);

#endif /* APP_PANORAMA_H */
