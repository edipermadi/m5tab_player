#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern TaskHandle_t plat_tasks[2];      /* by thread_kind_t */
void plat_init(void);
/* the board's own sound output is powered */
bool plat_board_sound(void);
/* average battery current by screen and sound state, on battery only */
void plat_drain_print(void);
unsigned plat_underruns(void);          /* times the sound queue ran dry while playing */
