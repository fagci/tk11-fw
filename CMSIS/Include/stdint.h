/* stdint.h shim для совместимости SDK (2013) с arm-none-eabi-gcc 13+
 * Проблема: type.h определяет int32_t как 'int', gcc 13 — как 'long int'.
 * Решение: патчим __INT32_TYPE__ и __UINT32_TYPE__ перед системным stdint.h */
#ifndef _SDK_STDINT_SHIM_H_
#define _SDK_STDINT_SHIM_H_

#undef  __INT32_TYPE__
#define __INT32_TYPE__  int

#undef  __UINT32_TYPE__
#define __UINT32_TYPE__ unsigned int

/* Включаем следующий stdint.h в цепочке поиска (системный) */
#include_next <stdint.h>

#endif /* _SDK_STDINT_SHIM_H_ */
