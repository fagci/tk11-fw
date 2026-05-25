#ifndef __DEBUG_H__
#define __DEBUG_H__

#include <stdint.h>

void debug_init(void);
void debug_print(const char *s);
void debug_println(const char *s);
void debug_hex(const char *label, uint32_t val);

#endif
