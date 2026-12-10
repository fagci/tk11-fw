#ifndef APP_LOOT_H
#define APP_LOOT_H

#include "../driver/keyboard.h"
#include "type.h"

/* Список находок (loot) в духе rt880-fw: частота, время/длительность,
 * модуляция/полоса, пик RSSI, чёрный/белый список. Хранится в RAM. */
#define LOOT_SIZE_MAX 100

typedef struct {
  uint32_t f;            /* 10 Гц */
  uint16_t last_time;    /* сек (systick_ms()/1000) */
  uint16_t duration;     /* сек, накопительно */
  uint8_t modulation : 3;
  uint8_t bw : 3;
  uint8_t radio : 2;
  uint8_t blacklist : 1;
  uint8_t whitelist : 1;
  uint8_t open : 1;
  uint8_t hits : 4;
  uint8_t _pad : 1;
  uint8_t peak; /* rssi >> 1 */
} Loot;

extern Loot *gLastActiveLoot;

uint16_t LOOT_Size(void);
Loot *LOOT_Item(uint16_t i);
Loot *LOOT_Get(uint32_t f);
int16_t LOOT_IndexOf(const Loot *item);

Loot *LOOT_Add(uint32_t f);
void LOOT_Remove(uint16_t i);
void LOOT_Clear(void);

Loot *LOOT_Hit(uint32_t f, uint16_t rssi, uint8_t mod, uint8_t bw);
void LOOT_Close(uint32_t f);
bool LOOT_IsSkipped(uint32_t f, uint32_t tol, bool monitor);

void LOOT_BlacklistLast(void);
void LOOT_WhitelistLast(void);
void LOOT_BlacklistF(uint32_t f);
void LOOT_WhitelistF(uint32_t f);
void LOOT_ToggleBlacklist(Loot *item);
void LOOT_ToggleWhitelist(Loot *item);
uint32_t LOOT_SecondsAgo(const Loot *item);

/* Экран списка находок. */
bool LOOT_IsActive(void);
void LOOT_Open(void);
void LOOT_HandleKey(KEY_Code_t key, KEY_State_t event);
void LOOT_Render(void);

#endif /* APP_LOOT_H */
