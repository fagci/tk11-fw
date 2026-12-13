#ifndef UI_TOAST_H
#define UI_TOAST_H

#include "type.h"

void TOAST_Push(const char *pattern, ...);
void TOAST_Update(void);
void TOAST_Render(void);

#endif /* end of include guard: UI_TOAST_H */
