#ifndef APP_ANALYSER_H
#define APP_ANALYSER_H

#include "../driver/keyboard.h"
#include "type.h"

/* Анализатор спектра: первый приёмник свипует выбранный диапазон, второй
 * слушает найденные сигналы (в отличие от k1-fw проход не останавливается). */
bool ANALYSER_IsActive(void);
bool ANALYSER_Start(void);
void ANALYSER_Stop(void);
void ANALYSER_HandleKey(KEY_Code_t key, KEY_State_t event);
void ANALYSER_Update(void);
void ANALYSER_Render(void);

#endif /* end of include guard: APP_ANALYSER_H */
