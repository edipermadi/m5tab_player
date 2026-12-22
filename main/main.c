/*
 * TabAmp: a Winamp-style MP3/Opus player for the M5Stack Tab5 (ESP32-P4).
 *   bsp/   the board: power, panel, touch, codec, battery (from m5tab_tiny386)
 *   port/  core/platform.h and LVGL on that board
 *   core/  files, decoders, equalizer, playlist, player: portable
 *   ui/    the LVGL screen: portable (tools/sim runs core + ui on a PC)
 */
#include <sys/stat.h>
#include "bsp/bsp_board.h"
#include "core/player.h"
#include "core/platform.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lvgl.h"
#include "port/lvgl_tab5.h"
#include "port/plat_tab5.h"
#include "port/serial_cmd.h"
#include "port/storage.h"
#include "ui/ui.h"

static const char *TAG = "tabamp";
static bool s_card;

static void ui_task(void *arg)
{
    lvgl_tab5_init(arg);
    ui_start(s_card ? "/sdcard" : NULL);
    for (;;) {
        uint32_t ms = lv_timer_handler();
        vTaskDelay(pdMS_TO_TICKS(ms < 1 ? 1 : ms > 10 ? 10 : ms) + 1);
    }
}

void app_main(void)
{
    esp_lcd_panel_handle_t panel = NULL;
    serial_cmd_start();
    ESP_ERROR_CHECK(bsp_i2c_init(NULL));
    esp_err_t err = bsp_display_new(&panel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "panel: %s", bsp_display_panel_name());
    bsp_c6_power(false);        /* no Wi-Fi here: save its power */
    plat_init(panel);
    s_card = storage_init();
    if (s_card) {
        struct stat st;
        bool music = stat("/sdcard/Music", &st) == 0 && S_ISDIR(st.st_mode);
        player_init("/sdcard/tabamp.m3u8", music ? "/sdcard/Music" : "/sdcard");
    }
    xTaskCreatePinnedToCore(ui_task, "ui", 16 * 1024, panel, 4, NULL, 1);
    ESP_LOGI(TAG, "free: internal %u KB, PSRAM %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >> 10),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >> 10));
}
