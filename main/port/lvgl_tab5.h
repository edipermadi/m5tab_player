#pragma once
#include "esp_lcd_panel_ops.h"

/* LVGL's display and touch input on the Tab5. Call from the task that then
 * runs lv_timer_handler(). */
void lvgl_tab5_init(esp_lcd_panel_handle_t panel);
/* since the last call: screen updates, the slowest one, the largest one's pixels,
 * and how many redrew the whole screen */
void lvgl_tab5_stats(unsigned *frames, unsigned *slowest_ms, unsigned *most_px, unsigned *full);
/* the frame buffer on the screen */
void *lvgl_tab5_front(void);
