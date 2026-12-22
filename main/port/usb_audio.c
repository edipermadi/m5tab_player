/*
 * USB Audio Class 1.0 output on the USB-A port (the P4's high-speed OTG
 * controller; the USB-C port with the console is a separate one). The 5 V is
 * switched on in bsp_power.c.
 *
 * Espressif's class driver calls back from its own task. Everything that opens,
 * closes or sends control requests is passed on to usb_audio_task, as those
 * calls wait for the bus. s_lock keeps the audio thread's writes and the
 * closing of the device apart.
 */
#include "usb_audio.h"
#include <stdatomic.h>
#include <stdlib.h>
#include "../bsp/bsp_board.h"
#include "../core/hid_keys.h"
#include "../core/resample.h"
#include "esp_heap_caps.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/hid_host.h"
#include "usb/uac_host.h"
#include "usb/usb_host.h"

static const char *TAG = "usb_audio";

#define QUEUE_FRAMES BSP_AUDIO_DMA_FRAMES   /* as long as the speaker's at 48 kHz */
#define TASK_PRIO    12                     /* over the decoder: the bus needs data every few ms */
#define STALL_US     500000

typedef enum { EV_CONNECTED, EV_GONE, EV_VOLUME, EV_STALLED, EV_BUTTONS } event_kind_t;
typedef struct {
    event_kind_t kind;
    uint8_t addr, iface;
    uac_host_device_handle_t dev;
    hid_host_device_handle_t hid;
} event_t;

static QueueHandle_t s_events;
static SemaphoreHandle_t s_lock;
static uac_host_device_handle_t s_dev;      /* changed by usb_audio_task, under s_lock */
static atomic_bool s_active;
static atomic_int s_rate;                   /* the device's */
static atomic_int s_volume = 60;
static atomic_bool s_volume_sent;           /* an EV_VOLUME is on its way */
static _Atomic float s_gain;                /* in software: mute, or no volume control */
static bool s_has_volume;
static atomic_int s_keys;                   /* volume presses not yet fetched */
static int16_t s_db_min, s_db_max;          /* 1/256 dB */

static void post(event_t e)
{
    if (xQueueSend(s_events, &e, 0) != pdTRUE) {
        ESP_LOGE(TAG, "event %d lost", e.kind);
    }
}

static void on_device(uac_host_device_handle_t dev, const uac_host_device_event_t event, void *arg)
{
    if (event == UAC_HOST_DRIVER_EVENT_DISCONNECTED) {
        post((event_t){ .kind = EV_GONE, .dev = dev });
    }
}

static void on_driver(uint8_t addr, uint8_t iface, const uac_host_driver_event_t event, void *arg)
{
    if (event == UAC_HOST_DRIVER_EVENT_TX_CONNECTED) {      /* microphones are left alone */
        post((event_t){ .kind = EV_CONNECTED, .addr = addr, .iface = iface });
    }
}

/* The buttons: a separate HID interface. The headset may change its own
   loudness as well; the player's volume moves along, as a PC's does. */
static void on_buttons(hid_host_device_handle_t hid, const hid_host_interface_event_t event, void *arg)
{
    hid_keys_t *keys = arg;
    if (event == HID_HOST_INTERFACE_EVENT_INPUT_REPORT) {
        uint8_t report[64];
        size_t len = 0;
        if (hid_host_device_get_raw_input_report_data(hid, report, sizeof(report), &len) == ESP_OK) {
            s_keys += hid_keys_read(keys, report, len);
        }
    } else if (event == HID_HOST_INTERFACE_EVENT_DISCONNECTED) {
        hid_host_device_close(hid);
        free(keys);
    }
}

static void on_hid(hid_host_device_handle_t hid, const hid_host_driver_event_t event, void *arg)
{
    if (event == HID_HOST_DRIVER_EVENT_CONNECTED) {
        post((event_t){ .kind = EV_BUTTONS, .hid = hid });
    }
}

static void open_buttons(hid_host_device_handle_t hid)
{
    hid_keys_t *keys = calloc(1, sizeof(*keys));
    const hid_host_device_config_t cfg = { .callback = on_buttons, .callback_arg = keys };
    if (!keys || hid_host_device_open(hid, &cfg) != ESP_OK) {
        free(keys);
        return;
    }
    size_t len = 0;
    const uint8_t *desc = hid_host_get_report_descriptor(hid, &len);
    /* without volume keys it stays open but is not listened to */
    if (desc && hid_keys_parse(keys, desc, len)) {
        esp_err_t err = hid_host_device_start(hid);
        ESP_LOGI(TAG, "volume keys: %s", esp_err_to_name(err));
    }
}

/* 48 kHz if the device has it, else 44.1; 0 if neither in 16-bit stereo */
static int pick_rate(uac_host_device_handle_t dev)
{
    static const int wanted[] = { 48000, 44100 };
    uac_host_dev_info_t info;
    if (uac_host_get_device_info(dev, &info) != ESP_OK) {
        return 0;
    }
    ESP_LOGI(TAG, "device %04x:%04x", info.VID, info.PID);
    for (int w = 0; w < 2; w++) {
        for (int i = 1; i <= info.iface_alt_num; i++) {
            uac_host_dev_alt_param_t p;
            if (uac_host_get_device_alt_param(dev, i, &p) != ESP_OK || p.format != 1 || p.channels != 2 ||
                p.bit_resolution != 16 || p.subframe_size != 2) {
                continue;
            }
            if (p.sample_freq_type == 0) {
                if (p.sample_freq_lower <= wanted[w] && p.sample_freq_upper >= wanted[w]) {
                    return wanted[w];
                }
                continue;
            }
            for (int k = 0; k < p.sample_freq_type && k < UAC_FREQ_NUM_MAX; k++) {
                if (p.sample_freq[k] == wanted[w]) {
                    return wanted[w];
                }
            }
        }
    }
    return 0;
}

/* The speaker's curve: 1..100 % is -47.5..0 dB below the loudest */
static void apply_volume(uac_host_device_handle_t dev)
{
    int percent = s_volume;
    float down = (100 - percent) * 0.475f;      /* dB */
    if (percent <= 0) {
        s_gain = 0;
        return;
    }
    if (s_has_volume) {
        int db = s_db_max - (int)(down * 256);
        esp_err_t err = uac_host_device_set_volume_db(dev, db < s_db_min ? s_db_min : db);
        if (err == ESP_OK) {
            s_gain = 1;
            return;
        }
        ESP_LOGW(TAG, "volume: %s", esp_err_to_name(err));
        return;                                 /* the last volume stays */
    }
    s_gain = __builtin_powf(10, -down / 20);
}

static void open_device(uint8_t addr, uint8_t iface)
{
    if (s_dev) {
        ESP_LOGW(TAG, "a second sound device is ignored");
        return;
    }
    uac_host_device_handle_t dev;
    const uac_host_device_config_t cfg = {
        .addr = addr,
        .iface_num = iface,
        .buffer_size = QUEUE_FRAMES * 4,
        .callback = on_device,
        .buffer_heap_caps = MALLOC_CAP_SPIRAM,
    };
    esp_err_t err = uac_host_device_open(&cfg, &dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "open: %s", esp_err_to_name(err));
        return;
    }
    int rate = pick_rate(dev);
    if (!rate) {
        ESP_LOGE(TAG, "no 16-bit stereo at 48 or 44.1 kHz");
        uac_host_device_close(dev);
        return;
    }
    /* not streaming until the volume is right */
    const uac_host_stream_config_t stream = {
        .channels = 2, .bit_resolution = 16, .sample_freq = rate, .flags = FLAG_STREAM_SUSPEND_AFTER_START,
    };
    err = uac_host_device_start(dev, &stream);
    if (err == ESP_OK) {
        uac_host_device_set_mute(dev, false);       /* not all have it */
        s_has_volume = uac_host_device_set_volume(dev, 0) == ESP_OK &&
                       uac_host_device_get_volume_db(dev, &s_db_min) == ESP_OK &&
                       uac_host_device_set_volume(dev, 100) == ESP_OK &&
                       uac_host_device_get_volume_db(dev, &s_db_max) == ESP_OK && s_db_max > s_db_min;
        s_gain = 0;
        apply_volume(dev);
        err = uac_host_device_resume(dev);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "start: %s", esp_err_to_name(err));
        uac_host_device_close(dev);
        return;
    }
    if (s_has_volume) {
        ESP_LOGI(TAG, "sound goes to USB, %d Hz, volume %d..%d dB", rate, s_db_min / 256, s_db_max / 256);
    } else {
        ESP_LOGI(TAG, "sound goes to USB, %d Hz, volume in software", rate);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_dev = dev;
    s_rate = rate;
    s_active = true;
    xSemaphoreGive(s_lock);
}

static void usb_audio_task(void *arg)
{
    event_t e;
    for (;;) {
        xQueueReceive(s_events, &e, portMAX_DELAY);
        switch (e.kind) {
        case EV_CONNECTED:
            open_device(e.addr, e.iface);
            break;
        case EV_GONE:
            if (e.dev != s_dev) {
                break;
            }
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_active = false;
            s_dev = NULL;
            xSemaphoreGive(s_lock);
            uac_host_device_close(e.dev);
            ESP_LOGI(TAG, "unplugged");
            break;
        case EV_VOLUME:
            s_volume_sent = false;
            if (s_dev) {
                apply_volume(s_dev);
            }
            break;
        case EV_BUTTONS:
            open_buttons(e.hid);
            break;
        case EV_STALLED:
            /* after transfer errors the driver only sends again once a write
               succeeds, which a full queue prevents: empty it */
            if (s_dev && e.dev == s_dev) {
                ESP_LOGW(TAG, "stalled, restarting the stream");
                xSemaphoreTake(s_lock, portMAX_DELAY);
                uac_host_device_suspend(s_dev);
                uac_host_device_resume(s_dev);
                xSemaphoreGive(s_lock);
            }
            break;
        }
    }
}

static void usb_lib_task(void *arg)
{
    const usb_host_config_t host = { .intr_flags = ESP_INTR_FLAG_LOWMED };
    esp_err_t err = usb_host_install(&host);
    if (err == ESP_OK) {
        const uac_host_driver_config_t uac = {
            .create_background_task = true,
            .task_priority = TASK_PRIO,
            .stack_size = 4096,
            .core_id = 1,
            .callback = on_driver,
        };
        err = uac_host_install(&uac);
    }
    if (err == ESP_OK) {
        const hid_host_driver_config_t hid = {
            .create_background_task = true,
            .task_priority = 5,
            .stack_size = 4096,
            .core_id = 1,
            .callback = on_hid,
        };
        esp_err_t e = hid_host_install(&hid);
        if (e != ESP_OK) {
            ESP_LOGW(TAG, "no headset buttons: %s", esp_err_to_name(e));
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no USB sound: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    for (;;) {
        uint32_t flags;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
    }
}

void usb_audio_start(void)
{
    s_events = xQueueCreate(16, sizeof(event_t));
    s_lock = xSemaphoreCreateMutex();
    if (!s_events || !s_lock ||
        xTaskCreatePinnedToCore(usb_audio_task, "usb_audio", 4096, NULL, 5, NULL, 1) != pdPASS ||
        xTaskCreatePinnedToCore(usb_lib_task, "usb_lib", 4096, NULL, TASK_PRIO, NULL, 1) != pdPASS) {
        ESP_LOGE(TAG, "no USB sound: out of memory");
    }
}

bool usb_audio_active(void) { return s_active; }

static bool push(int16_t *pcm, int frames)
{
    float gain = s_gain;
    if (gain != 1) {
        for (int i = 0; i < 2 * frames; i++) {
            pcm[i] = (int16_t)(pcm[i] * gain);
        }
    }
    int64_t t0 = esp_timer_get_time();
    for (;;) {
        /* short waits, so that unplugging is not held up */
        xSemaphoreTake(s_lock, portMAX_DELAY);
        uac_host_device_handle_t dev = s_dev;
        esp_err_t err = dev ? uac_host_device_write(dev, (uint8_t *)pcm, frames * 4, pdMS_TO_TICKS(20)) : ESP_OK;
        xSemaphoreGive(s_lock);
        if (!dev) {
            return false;
        }
        if (err == ESP_OK) {
            return true;
        }
        if (esp_timer_get_time() - t0 > STALL_US) {
            post((event_t){ .kind = EV_STALLED, .dev = dev });
            return false;
        }
        vTaskDelay(1);
    }
}

void usb_audio_write(const int16_t *stereo, int frames, int rate)
{
    static resample_t rs;
    static int16_t out[2 * (RS_BLOCK * 6 + 2)];     /* 8 to 48 kHz is the most */
    int to = s_rate;
    bool convert = rate != to;
    if (convert && !resample_set(&rs, rate, to)) {
        ESP_LOGE(TAG, "no memory to convert %d Hz", rate);
        vTaskDelay(pdMS_TO_TICKS(frames * 1000 / rate));
        return;
    }
    while (frames > 0) {
        int n = frames < RS_BLOCK ? frames : RS_BLOCK, made = n;
        if (convert) {
            made = resample_run(&rs, stereo, n, out);
        } else {
            __builtin_memcpy(out, stereo, n * 4);
        }
        if (made && !push(out, made)) {
            return;
        }
        stereo += 2 * n;
        frames -= n;
    }
}

int usb_audio_latency(int rate)
{
    int to = s_rate;
    return to ? (int)((int64_t)QUEUE_FRAMES * rate / to) : QUEUE_FRAMES;
}

int usb_audio_keys(void) { return atomic_exchange(&s_keys, 0); }

void usb_audio_volume(int percent)
{
    s_volume = percent;
    if (s_events && !atomic_exchange(&s_volume_sent, true)) {
        post((event_t){ .kind = EV_VOLUME });
    }
}
