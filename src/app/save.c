#include "save.h"

#include "../driver/debug.h"
#include "../driver/systick.h"
#include "analyser.h"
#include "backlight.h"
#include "fc.h"
#include "hfscan.h"
#include "loot.h"
#include "panorama.h"
#include "scan.h"
#include "settings.h"
#include "spi_flash.h"
#include "test.h"
#include <string.h>

/* Два сектора 4 КБ в конце SPI NOR (A/B). В отличие от старой схемы
 * (erase всей 4-КБ области на каждую запись), теперь записи ДОПИСЫВАЮТСЯ в
 * активный сектор по 64 байта; erase нужен только когда сектор заполнился
 * (раз в ~64 сохранения). Это и ресурс flash бережёт, и убирает долгий
 * блокирующий erase, из-за которого моргала подсветка при каждом save.
 * Секторы в регионе калибровки/каналов (0x090000..0x0A0FFF) не трогаем. */
#define REC_MAGIC 0x3153564Eu /* "NVS1" */
#define REC_VERSION 2u
#define SLOT_SIZE 0x1000u
#define REC_MAX 0xC0u
#define ENTRY_SIZE 64u /* sizeof(RecHdr) + sizeof(SaveData), выровнено */
#define SCAN_BOTTOM 0x0B0000u

typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint16_t version;
  uint16_t size;
  uint32_t seq;
  uint32_t crc;
} RecHdr;

_Static_assert(sizeof(RecHdr) == 16u, "RecHdr must be 16 bytes");
_Static_assert(sizeof(SaveData) + sizeof(RecHdr) <= ENTRY_SIZE,
               "SaveData too big for ENTRY_SIZE");

enum { SLOT_EMPTY = 0, SLOT_OURS, SLOT_BROKEN, SLOT_FOREIGN };

typedef struct {
  int state;
  uint32_t next_off; /* смещение после последней валидной записи */
  bool appendable;   /* 64 байта по next_off пусты (0xFF) */
  uint32_t seq;      /* seq последней валидной записи сектора */
  SaveData data;
} SectorScan;

static uint32_t s_cap;
static uint32_t s_slots[2];
static bool s_ready;
static bool s_have;
static SaveData s_cache;
static uint32_t s_seq;
static int8_t s_active = -1; /* сектор, в который дописываем */
static uint16_t s_off;       /* следующее свободное смещение в активном */
static int8_t s_latest = -1; /* сектор с самой свежей записью */
static bool s_pending;
static uint32_t s_deadline;
static bool s_saving;

static uint32_t crc32(const uint8_t *p, uint32_t n) {
  uint32_t c = 0xFFFFFFFFu;
  while (n--) {
    c ^= *p++;
    for (uint8_t k = 0; k < 8u; k++)
      c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  return ~c;
}

/* Готовы ли ENTRY_SIZE байт по адресу к записи без erase (всё 0xFF). */
static bool page_blank(uint32_t addr) {
  uint8_t buf[ENTRY_SIZE];
  if (SpiFlashRead(addr, buf, sizeof(buf)) != 0)
    return false;
  for (uint32_t i = 0; i < sizeof(buf); i++)
    if (buf[i] != 0xFFu)
      return false;
  return true;
}

static bool sector_empty(uint32_t addr) {
  uint8_t buf[128];
  for (uint32_t off = 0; off < SLOT_SIZE; off += sizeof(buf)) {
    if (SpiFlashRead(addr + off, buf, sizeof(buf)) != 0)
      return false;
    for (uint32_t i = 0; i < sizeof(buf); i++)
      if (buf[i] != 0xFFu)
        return false;
  }
  return true;
}

/* Проход по сектору: собираем цепочку валидных записей с начала. Останавли-
 * ваемся на первой невалидной (оборванная запись при пропаже питания). */
static void scan_sector(uint32_t addr, SectorScan *s) {
  s->state = SLOT_EMPTY;
  s->next_off = 0;
  s->appendable = false;
  s->seq = 0;
  bool have = false;
  uint32_t off = 0;
  for (; off + ENTRY_SIZE <= SLOT_SIZE; off += ENTRY_SIZE) {
    RecHdr h;
    if (SpiFlashRead(addr + off, (uint8_t *)&h, sizeof(h)) != 0)
      break;
    if (h.magic != REC_MAGIC)
      break;
    if (h.version != REC_VERSION || h.size != sizeof(SaveData) ||
        h.size > REC_MAX)
      break;
    SaveData d;
    if (SpiFlashRead(addr + off + sizeof(h), (uint8_t *)&d, h.size) != 0)
      break;
    if (crc32((uint8_t *)&d, h.size) != h.crc)
      break;
    have = true;
    s->seq = h.seq;
    s->data = d;
  }
  s->next_off = off;
  s->appendable = (off + ENTRY_SIZE <= SLOT_SIZE) && page_blank(addr + off);
  if (have) {
    s->state = SLOT_OURS;
    return;
  }
  if (page_blank(addr)) {
    s->state = SLOT_EMPTY;
  } else {
    RecHdr h;
    if (SpiFlashRead(addr, (uint8_t *)&h, sizeof(h)) == 0 &&
        h.magic == REC_MAGIC)
      s->state = SLOT_BROKEN;
    else
      s->state = SLOT_FOREIGN;
  }
}

static void flash_unlock(void) {
  static const uint8_t key[3] = {0x35, 0xBA, 0x69};
  int32_t rc = SpiFlashIOCtl(IOCTL_FLASH_UNPROTECT, key, 3);
  debug_hex("[nvs] unlock rc", (uint32_t)rc);
}

static int32_t erase_sector(uint32_t addr) {
  int32_t rc = SpiFlashErase(addr, SLOT_SIZE);
  if (rc != 0) {
    debug_hex("[nvs] erase rc", (uint32_t)rc);
    flash_unlock();
    rc = SpiFlashErase(addr, SLOT_SIZE);
  }
  return rc;
}

static int32_t write_block(uint32_t addr, const uint8_t *buf, uint32_t len) {
  int32_t rc = SpiFlashWrite(addr, (uint8_t *)buf, len);
  if (rc != 0) {
    debug_hex("[nvs] write rc", (uint32_t)rc);
    flash_unlock();
    rc = SpiFlashWrite(addr, (uint8_t *)buf, len);
  }
  return rc;
}

static bool locate(void) {
  SPI_FLASH_INFO info;
  memset(&info, 0, sizeof(info));
  if (SpiFlashGetInfo(&info) != 0) {
    debug_println("[nvs] no flash info");
    return false;
  }
  s_cap = info.Capacity;
  debug_hex("[nvs] mid/did", ((uint32_t)info.Mid << 16) | info.Did);
  debug_hex("[nvs] cap", s_cap);

  uint32_t base;
  if (s_cap >= 0x100000u && s_cap <= 0x800000u &&
      (s_cap & (s_cap - 1u)) == 0u)
    base = s_cap - 0x2000u;
  else
    base = 0x0FE000u; /* минимум 1 МБ: калибровка лежит на 0x090000 */

  for (uint8_t tries = 0; tries < 16u && base >= SCAN_BOTTOM;
       tries++, base -= SLOT_SIZE) {
    SectorScan a, b;
    scan_sector(base, &a);
    scan_sector(base + SLOT_SIZE, &b);
    /* Чужой (стоковый) сектор не трогаем: ищем пару без FOREIGN. */
    if (a.state == SLOT_FOREIGN || b.state == SLOT_FOREIGN)
      continue;

    s_slots[0] = base;
    s_slots[1] = base + SLOT_SIZE;
    s_ready = true;

    bool va = (a.state == SLOT_OURS), vb = (b.state == SLOT_OURS);
    int8_t latest = -1;
    if (va && vb)
      latest = ((int32_t)(a.seq - b.seq) > 0) ? 0 : 1;
    else if (va)
      latest = 0;
    else if (vb)
      latest = 1;

    if (latest >= 0) {
      s_have = true;
      s_seq = (latest == 0) ? a.seq : b.seq;
      s_cache = (latest == 0) ? a.data : b.data;
      s_active = latest;
      s_off = (uint16_t)((latest == 0) ? a.next_off : b.next_off);
    } else {
      s_have = false;
      s_seq = 0;
      if (a.state == SLOT_EMPTY) {
        s_active = 0;
        s_off = 0;
      } else if (b.state == SLOT_EMPTY) {
        s_active = 1;
        s_off = 0;
      } else {
        s_active = 0; /* оба битые — первый save переключится на другой */
        s_off = 0;
      }
    }
    s_latest = latest;
    debug_hex("[nvs] slots", base);
    debug_hex("[nvs] seq", s_seq);
    return true;
  }

  debug_println("[nvs] no free sectors");
  return false;
}

void SAVE_Init(void) {
  s_ready = false;
  s_have = false;
  s_latest = -1;
  s_active = -1;
  s_off = 0;
  s_pending = false;
  s_saving = false;
  s_seq = 0;
  SpiFlashInfoInit();
  locate();
}

bool SAVE_Load(SaveData *out) {
  if (!s_have)
    return false;
  *out = s_cache;
  return true;
}

void SAVE_Cancel(void) { s_pending = false; }

void SAVE_MarkDirty(void) {
  s_pending = true;
  s_deadline = systick_ms() + SAVE_DELAY_MS;
}

static bool mode_busy(void) {
  return TEST_Active() || SCAN_IsActive() || SCAN_UiActive() ||
         LOOT_IsActive() || FC_IsActive() || PANORAMA_Active() ||
         ANALYSER_IsActive() || HFSCAN_IsActive();
}

static void snapshot(SaveData *d) {
  memset(d, 0, sizeof(*d));
  d->contrast = SETTINGS_Contrast();
  d->bl_max = BL_GetMax();
  d->bl_min = BL_GetMin();
  d->bl_time = BL_GetTime();
  d->bl_sql = BL_GetSqlMode();
  d->rssi_updates = RADIO_RssiUpdatesEnabled();
  d->multiwatch = RADIO_MultiwatchOn();
  d->scan_need = SCAN_ConfirmNeed();
  d->scan_noise = SCAN_NoiseMargin();
  d->scan_glitch = SCAN_GlitchMax();
  d->scan_margin = (uint8_t)SCAN_Margin();
  d->scan_dwell = SCAN_Dwell();
  d->scan_confirm = SCAN_Confirm();
  d->vfo[0] = gVfo[0];
  d->vfo[1] = gVfo[1];
  d->vfo[0].sql_open = false;
  d->vfo[1].sql_open = false;
  d->active_vfo = gActiveVfo;
}

void SAVE_Now(void) {
  if (!s_ready || s_saving) {
    debug_println("[nvs] not ready");
    return;
  }
  if (mode_busy()) {
    debug_println("[nvs] busy, save later");
    return;
  }

  s_saving = true;
  SaveData d;
  snapshot(&d);

  /* Ничего не поменялось — не тратим цикл записи. */
  if (s_have && memcmp(&d, &s_cache, sizeof(d)) == 0) {
    s_pending = false;
    s_saving = false;
    debug_println("[nvs] unchanged");
    return;
  }

  /* Куда писать: дописать в активный сектор (без erase), иначе — перейти в
   * другой сектор с начала (при необходимости с erase). */
  bool can_append = (s_active >= 0) && (s_off + ENTRY_SIZE <= SLOT_SIZE) &&
                    page_blank(s_slots[s_active] + s_off);
  uint8_t target;
  uint32_t woff;
  if (can_append) {
    target = (uint8_t)s_active;
    woff = s_off;
  } else {
    target = (s_active == 0) ? 1u : 0u;
    woff = 0;
  }
  bool need_erase = !page_blank(s_slots[target] + woff);
  uint32_t addr = s_slots[target] + woff;
  uint32_t seq = s_seq + 1u;

  RecHdr h;
  h.magic = REC_MAGIC;
  h.version = REC_VERSION;
  h.size = (uint16_t)sizeof(d);
  h.seq = seq;
  h.crc = crc32((const uint8_t *)&d, sizeof(d));

  static uint8_t buf[ENTRY_SIZE];
  memset(buf, 0xFF, sizeof(buf));
  memcpy(buf, &h, sizeof(h));
  memcpy(buf + sizeof(h), &d, sizeof(d));
  uint32_t len = (uint32_t)sizeof(h) + sizeof(d);

  int32_t rc = 0;
  if (need_erase) {
    debug_hex("[nvs] erase slot", target);
    rc = erase_sector(s_slots[target]);
  }
  if (rc == 0)
    rc = write_block(addr, buf, len);

  if (rc == 0) {
    SaveData v;
    RecHdr vh;
    if (SpiFlashRead(addr, (uint8_t *)&vh, sizeof(vh)) != 0 ||
        vh.magic != REC_MAGIC || vh.seq != seq ||
        SpiFlashRead(addr + sizeof(vh), (uint8_t *)&v, vh.size) != 0 ||
        memcmp(&v, &d, sizeof(d)) != 0)
      rc = -1;
  }

  if (rc == 0) {
    s_cache = d;
    s_have = true;
    s_seq = seq;
    s_active = (int8_t)target;
    s_off = (uint16_t)(woff + ENTRY_SIZE);
    s_latest = (int8_t)target;
    s_pending = false;
    debug_hex("[nvs] save ok seq", seq);
    debug_hex("[nvs] at", addr);
  } else {
    debug_hex("[nvs] save FAIL rc", (uint32_t)rc);
    s_pending = true;
    s_deadline = systick_ms() + 5000u;
  }
  s_saving = false;
}

void SAVE_Poll(uint32_t now) {
  if (!s_pending)
    return;
  if (mode_busy()) {
    s_deadline = now + SAVE_DELAY_MS;
    return;
  }
  if ((int32_t)(now - s_deadline) >= 0)
    SAVE_Now();
}

void SAVE_Info(void) {
  debug_hex("[nvs] cap", s_cap);
  debug_hex("[nvs] slot0", s_slots[0]);
  debug_hex("[nvs] slot1", s_slots[1]);
  debug_hex("[nvs] latest", (uint32_t)s_latest);
  debug_hex("[nvs] active/off", ((uint32_t)s_active << 16) | s_off);
  debug_hex("[nvs] seq", s_seq);
  debug_hex("[nvs] have/ready", ((uint32_t)s_have << 1) | s_ready);
}

void SAVE_Test(void) {
  if (!s_ready) {
    debug_println("[nvs] test: no slots");
    return;
  }
  uint32_t addr = s_slots[0] - SLOT_SIZE;
  if (addr < SCAN_BOTTOM) {
    debug_println("[nvs] test: no scratch");
    return;
  }
  if (!sector_empty(addr)) {
    debug_println("[nvs] test: scratch not empty");
    return;
  }

  uint8_t w[64], r[64];
  for (uint8_t i = 0; i < sizeof(w); i++)
    w[i] = (uint8_t)(0xA5u ^ (i * 37u));
  memset(r, 0, sizeof(r));

  debug_hex("[nvs] test at", addr);
  int32_t rc = erase_sector(addr);
  debug_hex("[nvs] test erase", (uint32_t)rc);
  if (rc == 0) {
    rc = write_block(addr, w, sizeof(w));
    debug_hex("[nvs] test write", (uint32_t)rc);
  }
  if (rc == 0) {
    rc = SpiFlashRead(addr, r, sizeof(r));
    debug_hex("[nvs] test read", (uint32_t)rc);
  }
  if (rc == 0 && memcmp(w, r, sizeof(w)) == 0)
    debug_println("[nvs] test PASS");
  else
    debug_println("[nvs] test FAIL");

  erase_sector(addr);
  (void)SpiFlashRead(addr, r, sizeof(r));
}

void SAVE_Print(void) {
  SaveData d;
  snapshot(&d);
  debug_hex("[cfg] contrast/blmax", ((uint32_t)d.contrast << 8) | d.bl_max);
  debug_hex("[cfg] blmin/bltime", ((uint32_t)d.bl_min << 8) | d.bl_time);
  debug_hex("[cfg] blsql", d.bl_sql);
  debug_hex("[cfg] rssi/mw", ((uint32_t)d.rssi_updates << 8) | d.multiwatch);
  debug_hex("[cfg] scan n/g/need", ((uint32_t)d.scan_noise << 16) |
                                      ((uint32_t)d.scan_glitch << 8) |
                                      d.scan_need);
  debug_hex("[cfg] scan margin/dwell", ((uint32_t)d.scan_margin << 16) |
                                          (d.scan_dwell & 0xFFFFu));
  debug_hex("[cfg] scan confirm", d.scan_confirm);
  debug_print("[cfg] A ");
  debug_f10(d.vfo[0].f10);
  debug_print(" B ");
  debug_f10(d.vfo[1].f10);
  debug_hex(" active", d.active_vfo);
}
