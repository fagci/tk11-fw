#ifndef APP_CONSOLE_H
#define APP_CONSOLE_H

/* Текстовые команды по отладочному UART (115200 8N1, RX = A24).
 * CONSOLE_Init() вызывать после keyboard_init(), который возвращает A24
 * в GPIO; иначе приём не заработает. */
void CONSOLE_Init(void);
void CONSOLE_Poll(void);

#endif /* APP_CONSOLE_H */
