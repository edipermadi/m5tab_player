#pragma once
#include "esp_lcd_panel_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern TaskHandle_t plat_tasks[2];      /* by thread_kind_t */
void plat_init(esp_lcd_panel_handle_t panel);
unsigned plat_underruns(void);          /* times the sound queue ran dry while playing */
