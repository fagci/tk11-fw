#ifndef __DEBUG_H__
#define __DEBUG_H__

#include <stdint.h>

void debug_init(void);
void debug_rx_init(void);
int debug_getc(void);
void debug_putc(char c);
void debug_u32(uint32_t v);
void debug_f10(uint32_t f);
void debug_print(const char *s);
void debug_println(const char *s);
void debug_hex(const char *label, uint32_t val);

#endif
