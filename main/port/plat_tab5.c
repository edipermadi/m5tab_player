/* core/platform.h on the Tab5 */
#include "../core/platform.h"
#include "plat_tab5.h"
#include "power.h"
#include "usb_audio.h"
#include "../bsp/bsp_board.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "plat";
static uint32_t s_rate;
static esp_lcd_panel_handle_t s_panel;
static int s_volume = 60;
static unsigned s_underruns;

unsigned plat_underruns(void) { return s_underruns; }

uint32_t plat_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
void plat_sleep_ms(int ms) { vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1); }

TaskHandle_t plat_tasks[2];

bool plat_thread(void (*fn)(void *), void *arg, const char *name, thread_kind_t kind)
{
    /* minimp3 and opus both decode on the stack. Audio has core 0 and the
       higher priority; the screen is drawn on core 1. */
    bool audio = kind == THREAD_AUDIO;
    return xTaskCreatePinnedToCore(fn, name, audio ? 48 * 1024 : 40 * 1024, arg, audio ? 10 : 2,
                                   &plat_tasks[kind], 0) == pdPASS;
}

void plat_init(esp_lcd_panel_handle_t panel)
{
    s_panel = panel;
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "settings will not be kept: %s", esp_err_to_name(err));
    }
    err = bsp_audio_init(44100);
    if (err == ESP_OK) {
        s_rate = 44100;
        bsp_audio_set_volume(s_volume);
    } else {
        ESP_LOGE(TAG, "no sound: %s", esp_err_to_name(err));
    }
    usb_audio_start();
}

bool audio_out_set_rate(uint32_t hz)
{
    if (hz != s_rate && s_rate && !usb_audio_active()) {
        /* the switch drops what is still queued: let the last track end first */
        vTaskDelay(pdMS_TO_TICKS(BSP_AUDIO_DMA_FRAMES * 1000 / s_rate) + 1);
    }
    if (bsp_audio_set_sample_rate(hz) != ESP_OK) {
        return false;
    }
    s_rate = hz;
    return true;
}

void audio_out_write(const int16_t *stereo, int frames)
{
    /* headphones in, or sound over USB: speaker off */
    static uint32_t checked;
    static bool phones, on_usb, quiet;
    uint32_t now = plat_ms();
    bool usb = usb_audio_active();
    if (now - checked > 500 || usb != on_usb) {
        checked = now;
        on_usb = usb;
        bool in = bsp_headphones_in();
        if (in != phones) {
            phones = in;
            ESP_LOGI(TAG, "headphones %s", in ? "in" : "out");
        }
        if ((in || usb) != quiet) {
            quiet = in || usb;
            bsp_audio_amp_set(!quiet);
        }
    }
    /* a gap between writes longer than what was queued means silence was heard;
       pauses and track changes over 2 s are not counted */
    static int64_t last_us;
    int64_t us = esp_timer_get_time();
    if (last_us && s_rate && us - last_us > (int64_t)audio_out_latency() * 1000000 / s_rate && us - last_us < 2000000) {
        s_underruns++;
    }
    esp_err_t err = ESP_OK;
    if (usb) {
        usb_audio_write(stereo, frames, s_rate);
    } else {
        err = bsp_audio_write(stereo, frames, 1000);
    }
    last_us = esp_timer_get_time();
    if (err != ESP_OK) {
        vTaskDelay(1);
    }
}

int audio_out_latency(void)
{
    return usb_audio_active() && s_rate ? usb_audio_latency(s_rate) : BSP_AUDIO_DMA_FRAMES;
}

void audio_out_volume(int percent)
{
    s_volume = percent;
    bsp_audio_set_volume(percent);
    usb_audio_volume(percent);
}

bool audio_out_usb(void) { return usb_audio_active(); }
int plat_volume_keys(void) { return usb_audio_keys(); }
int plat_play_key(void) { return usb_audio_play_key(); }
int plat_track_keys(void) { return usb_audio_track_keys(); }

void plat_brightness(int percent) { bsp_display_brightness_set(percent); }
void plat_power_off(void) { power_off_board(s_panel); }

int plat_battery(bool *charging)
{
    bsp_battery_t b;
    if (bsp_battery_read(&b) != ESP_OK || !b.present) {
        return -1;
    }
    *charging = b.current_ma > 10;
    return b.percent;
}

bool plat_settings_load(void *blob, size_t len)
{
    nvs_handle_t h;
    size_t n = len;
    if (nvs_open("tabamp", NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_get_blob(h, "ui", blob, &n);
    nvs_close(h);
    return err == ESP_OK && n == len;
}

void plat_settings_save(const void *blob, size_t len)
{
    nvs_handle_t h;
    if (nvs_open("tabamp", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, "ui", blob, len);
        nvs_commit(h);
        nvs_close(h);
    }
}
