#pragma once

#include <stdint.h>

uint32_t systick_ms(void);
void delay_ms(uint32_t ms);
void systick_init(void);
