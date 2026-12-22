#pragma once
#include "esp_lcd_panel_ops.h"

/* Everything off and the board powered down (on battery) or in deep sleep
   (on USB). Does not return. */
void power_off_board(esp_lcd_panel_handle_t panel) __attribute__((noreturn));
