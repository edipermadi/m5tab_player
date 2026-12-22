#pragma once
#include <stdbool.h>

void serial_cmd_start(void);
/* a touch scripted over the console: true while down */
bool serial_touch(int *x, int *y);
