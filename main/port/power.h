#pragma once

/* Everything off and the board powered down (on battery) or in deep sleep
   (on USB). Does not return. */
void power_off_board(void) __attribute__((noreturn));
