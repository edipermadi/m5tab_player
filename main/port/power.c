/*
 * Switching the Tab5 off, from m5tab_tiny386 (esp_main.c, power_off_board):
 * panel and backlight off, the expander-switched rails off, then the
 * PWROFF_PULSE. On battery that cuts the power (the side power button turns
 * it back on). On USB the board stays powered, so it deep sleeps with no
 * wake-up source and the reset button starts it again.
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "driver/gpio.h"
#include "bsp/bsp_board.h"
#include "power.h"

static const char *TAG = "power";

void power_off_board(esp_lcd_panel_handle_t panel)
{
    ESP_LOGW(TAG, "everything off, deep sleep (reset = power on)");

    bsp_audio_amp_set(false);

    bsp_display_brightness_set(0);
    if (panel) {
        esp_lcd_panel_disp_on_off(panel, false);
        esp_lcd_panel_disp_sleep(panel, true);
        vTaskDelay(pdMS_TO_TICKS(120)); /* sleep-in takes up to 120 ms */
    }
    /* backlight enable low through deep sleep (held where the chip can:
       P4 rev >= 3.0; earlier ones leave the pin to the board's pull-down) */
    gpio_reset_pin(BSP_LCD_BACKLIGHT_GPIO);
    gpio_set_direction(BSP_LCD_BACKLIGHT_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(BSP_LCD_BACKLIGHT_GPIO, 0);
    gpio_pulldown_en(BSP_LCD_BACKLIGHT_GPIO);
    gpio_hold_en(BSP_LCD_BACKLIGHT_GPIO);

    bsp_power_down();

    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(20));
    /* on battery the supply is cut here; on USB we get past it */
    bsp_power_off();
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    esp_deep_sleep_start();
}
