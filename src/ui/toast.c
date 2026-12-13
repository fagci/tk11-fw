#include "toast.h"

#include "../driver/systick.h"
#include "graphics.h"
#include <string.h>

#define MAX_EVENTS 3
#define EVENT_HEIGHT 10
#define EVENT_SLIDE_SPEED 1 /* пикселей за кадр */

typedef struct {
  char text[28];
  uint32_t timestamp;
  int8_t yOffset;
  bool active;
} ToastEvent_t;

static ToastEvent_t eventQueue[MAX_EVENTS];

void TOAST_Push(const char *pattern, ...) {
  char text[32] = {0};
  va_list args;
  va_start(args, pattern);
  vsnprintf(text, 31, pattern, args);
  va_end(args);

  gRedrawScreen = TRUE;
  UI_RequestRedraw();

  for (int i = MAX_EVENTS - 1; i > 0; i--)
    eventQueue[i] = eventQueue[i - 1];

  strncpy(eventQueue[0].text, text, sizeof(eventQueue[0].text) - 1);
  eventQueue[0].text[sizeof(eventQueue[0].text) - 1] = 0;
  eventQueue[0].timestamp = systick_ms();
  eventQueue[0].yOffset = EVENT_HEIGHT;
  eventQueue[0].active = true;
}

void TOAST_Update(void) {
  uint32_t now = systick_ms();
  bool hasActiveAnimations = false;

  for (int i = 0; i < MAX_EVENTS; i++) {
    if (!eventQueue[i].active)
      continue;

    uint32_t age = now - eventQueue[i].timestamp;

    if (age > 5000) {
      eventQueue[i].active = false;
      gRedrawScreen = TRUE;
      continue;
    }

    if (eventQueue[i].yOffset > 0) {
      eventQueue[i].yOffset -= EVENT_SLIDE_SPEED;
      if (eventQueue[i].yOffset < 0)
        eventQueue[i].yOffset = 0;
      hasActiveAnimations = true;
    }
  }

  if (hasActiveAnimations) {
    gRedrawScreen = TRUE;
    UI_RequestRedraw();
  }
}

void TOAST_Render(void) {
  int currentY = LCD_HEIGHT - EVENT_HEIGHT;

  for (int i = 0; i < MAX_EVENTS; i++) {
    if (!eventQueue[i].active)
      continue;

    int y = currentY - (i * EVENT_HEIGHT) + eventQueue[i].yOffset;

    if (y >= 0 && y < LCD_HEIGHT) {
      FillRect(0, y, LCD_WIDTH, EVENT_HEIGHT - 1, C_CLEAR);
      DrawRect(0, y, LCD_WIDTH, EVENT_HEIGHT - 1, C_FILL);
      PrintSmall(2, y + 6, "%s", eventQueue[i].text);
    }
  }
}
