#ifndef APP_VFO_H
#define APP_VFO_H

#include "../driver/keyboard.h"
#include "type.h"

void VFO_HandleKey(KEY_Code_t key, KEY_State_t event);
void VFO_Render(void);

#endif /* APP_VFO_H */
