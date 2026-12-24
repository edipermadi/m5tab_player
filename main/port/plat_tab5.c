/* core/platform.h on the Tab5 */
#include "../core/platform.h"
#include "plat_tab5.h"
#include "power.h"
#include "lvgl_tab5.h"
#include "usb_audio.h"
#include "../bsp/bsp_board.h"
#include <stdio.h>
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "plat";
static uint32_t s_rate;
static int s_volume = 60;
static unsigned s_underruns;
static bool s_amp_off;              /* as last set by the audio thread */
static volatile bool s_dark, s_sound_off, s_board_off;
static SemaphoreHandle_t s_clock_lock;

unsigned plat_underruns(void) { return s_underruns; }

uint32_t plat_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
void plat_sleep_ms(int ms) { vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1); }

/* Full speed for the screen; dark, half is enough to decode and a quarter to
   wait. Fixed steps, not the automatic scaling: that would switch at every
   tick. The display driver keeps the CPU at full speed for as long as it is
   there, so the ST712x panels, which stay on, never slow down. */
static void clock_update(void)
{
#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
    enum { FULL = 360 };
#else
    enum { FULL = 400 };
#endif
    if (!bsp_display_can_switch_off()) {
        return;
    }
    xSemaphoreTake(s_clock_lock, portMAX_DELAY);
    int mhz = !s_dark ? FULL : !s_sound_off ? FULL / 2 : FULL / 4;
    const esp_pm_config_t cfg = { .max_freq_mhz = mhz, .min_freq_mhz = mhz };
    esp_err_t err = esp_pm_configure(&cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "%d MHz: %s", mhz, esp_err_to_name(err));
    }
    xSemaphoreGive(s_clock_lock);
}

TaskHandle_t plat_tasks[2];

bool plat_thread(void (*fn)(void *), void *arg, const char *name, thread_kind_t kind)
{
    /* minimp3 and opus both decode on the stack. Audio has core 0 and the
       higher priority; the screen is drawn on core 1. */
    bool audio = kind == THREAD_AUDIO;
    return xTaskCreatePinnedToCore(fn, name, audio ? 48 * 1024 : 40 * 1024, arg, audio ? 10 : 2,
                                   &plat_tasks[kind], 0) == pdPASS;
}

void plat_init(void)
{
    s_clock_lock = xSemaphoreCreateMutex();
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

/* something plays, on the board or over USB */
static void sound_on(void)
{
    if (s_sound_off) {
        s_sound_off = false;
        clock_update();
    }
}

/* the board's own output: amp, codec and I2S */
static void board_sleep(void)
{
    if (!s_board_off) {
        bsp_audio_amp_set(false);
        s_amp_off = true;           /* the next write to the board decides anew */
        bsp_audio_sleep();
        s_board_off = true;
    }
}

static void board_wake(void)
{
    s_board_off = false;
    esp_err_t err = bsp_audio_wake();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sound: %s", esp_err_to_name(err));
    }
}

bool plat_board_sound(void) { return !s_board_off; }

void audio_out_sleep(void)
{
    board_sleep();
    if (!s_sound_off) {
        s_sound_off = true;
        clock_update();
    }
}

bool audio_out_set_rate(uint32_t hz)
{
    sound_on();
    if (hz != s_rate && s_rate && !s_board_off && !usb_audio_active()) {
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
    /* headphones in: speaker off; sound over USB: all of the board's output off */
    static uint32_t checked;
    static bool phones;
    sound_on();
    uint32_t now = plat_ms();
    bool usb = usb_audio_active();
    bool woken = !usb && s_board_off;
    if (usb) {
        board_sleep();
    } else if (woken) {
        board_wake();
    }
    if (!usb && (now - checked > 500 || woken)) {
        checked = now;
        bool in = bsp_headphones_in();
        if (in != phones) {
            phones = in;
            ESP_LOGI(TAG, "headphones %s", in ? "in" : "out");
        }
        if (in != s_amp_off) {
            s_amp_off = in;
            bsp_audio_amp_set(!in);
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

void plat_brightness(int percent)
{
    bool dark = percent <= 0;
    if (dark == s_dark) {
        bsp_display_brightness_set(percent);
    } else if (dark) {
        bsp_display_brightness_set(0);
        lvgl_tab5_sleep();
        s_dark = true;
        clock_update();
    } else {
        s_dark = false;
        clock_update();
        lvgl_tab5_wake();           /* drawn before it is lit */
        bsp_display_brightness_set(percent);
    }
}

void plat_power_off(void) { power_off_board(); }

/* battery drain by state, for the "power" command: the cable that carries
   the command also powers the board, so it is gathered while unplugged */
static struct { int64_t ma, mw; int n; } s_drain[2][2];

static void drain_add(const bsp_battery_t *b)
{
    static int last = -1;
    int state = s_dark << 1 | s_sound_off;
    /* one reading after a change is skipped, it may be from before */
    if (b->current_ma < -10 && state == last) {
        s_drain[s_dark][s_sound_off].ma -= b->current_ma;
        s_drain[s_dark][s_sound_off].mw -= (int64_t)b->current_ma * b->cell_mv * 2 / 1000;
        s_drain[s_dark][s_sound_off].n++;
    }
    last = b->current_ma < -10 ? state : -1;
}

void plat_drain_print(void)
{
    for (int d = 0; d < 2; d++) {
        for (int q = 0; q < 2; q++) {
            int n = s_drain[d][q].n;
            if (n) {
                printf("DRAIN screen %s, sound %s: %d mA, %d mW (%d readings)\n", d ? "off" : "on", q ? "off" : "on",
                       (int)(s_drain[d][q].ma / n), (int)(s_drain[d][q].mw / n), n);
            }
        }
    }
}

int plat_battery(bool *charging)
{
    bsp_battery_t b;
    if (bsp_battery_read(&b) != ESP_OK || !b.present) {
        return -1;
    }
    *charging = b.current_ma > 10;
    drain_add(&b);
    return b.percent;
}

bool plat_on_battery(void)
{
    /* on USB with the battery full the current is about 0 */
    bsp_battery_t b;
    return bsp_battery_read(&b) == ESP_OK && b.present && b.current_ma < -10;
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
