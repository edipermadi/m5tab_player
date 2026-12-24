#pragma once
#include <stdbool.h>
#include <stdint.h>

#define UI_W 720
#define UI_H 1280

/* Builds the screen on the default LVGL display. root: the card's mount point
 * (NULL: no card in). Everything after runs from LVGL timers. */
void ui_start(const char *root);
/* Every touch goes through here first: false while it only wakes the screen. */
bool ui_touch_activity(bool down);
/* Screen off at the next frame, for testing. From any thread. */
void ui_dark_now(void);
