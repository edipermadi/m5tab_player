#pragma once
#include <stdbool.h>

/* microSD card mounted at /sdcard; false without a card */
bool storage_init(void);
