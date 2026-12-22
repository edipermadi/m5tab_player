/*
 * Espressif's class driver (usb_host_uac) knows only version 1.0, so this
 * talks to the USB host library itself. Packets go out all the time while the
 * device is open, with silence when the queue is empty.
 */
#include "uac2.h"
#include <stdatomic.h>
#include <string.h>
#include "../core/uac2_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/ringbuf.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/usb_host.h"

static const char *TAG = "uac2";

#define TRANSFERS     3
#define PACKETS       8                         /* a transfer, 1 ms each */
#define PACKET_BYTES  (UAC2_RATE / 1000 * 4)
#define CONTROL_BYTES 64
#define CONTROL_MS    1000

enum { REQ_CUR = 1, REQ_RANGE = 2, REQ_SET_INTERFACE = 11 };
enum { CLOCK_RATE = 1, UNIT_MUTE = 1, UNIT_VOLUME = 2 };

static usb_host_client_handle_t s_client;
static void (*s_gone_cb)(void);
static SemaphoreHandle_t s_control_done;
static usb_transfer_t *s_control;
static atomic_bool s_control_busy;

static usb_device_handle_t s_dev;
static uac2_out_t s_out;
static bool s_claimed;
static RingbufHandle_t s_ring;
static usb_transfer_t *s_xfer[TRANSFERS];
static atomic_bool s_run, s_gone;
static atomic_int s_in_flight;
static int16_t s_min, s_max, s_step;

/* ---------------------------------------------------------------- control */
static void control_done(usb_transfer_t *t)
{
    s_control_busy = false;
    xSemaphoreGive(s_control_done);
}

static esp_err_t control(uint8_t type, uint8_t request, uint16_t value, uint16_t index, void *data, uint16_t len)
{
    if (s_control_busy || s_gone || len > CONTROL_BYTES) {
        return ESP_ERR_INVALID_STATE;
    }
    usb_setup_packet_t *setup = (usb_setup_packet_t *)s_control->data_buffer;
    uint8_t *body = s_control->data_buffer + sizeof(*setup);
    bool in = type & 0x80;
    setup->bmRequestType = type;
    setup->bRequest = request;
    setup->wValue = value;
    setup->wIndex = index;
    setup->wLength = len;
    if (!in && len) {
        memcpy(body, data, len);
    }
    s_control->device_handle = s_dev;
    s_control->bEndpointAddress = 0;
    s_control->callback = control_done;
    s_control->num_bytes = sizeof(*setup) + len;
    s_control->timeout_ms = CONTROL_MS;
    xSemaphoreTake(s_control_done, 0);          /* of one that came too late */
    s_control_busy = true;
    esp_err_t err = usb_host_transfer_submit_control(s_client, s_control);
    if (err != ESP_OK) {
        s_control_busy = false;
        return err;
    }
    if (xSemaphoreTake(s_control_done, pdMS_TO_TICKS(CONTROL_MS)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (s_control->status != USB_TRANSFER_STATUS_COMPLETED) {
        return ESP_FAIL;
    }
    if (in) {
        int got = s_control->actual_num_bytes - (int)sizeof(*setup);
        if (got < len) {
            return ESP_ERR_INVALID_SIZE;
        }
        memcpy(data, body, len);
    }
    return ESP_OK;
}

static esp_err_t class_request(bool get, uint8_t request, uint8_t what, uint8_t channel, uint8_t entity, void *data, uint16_t len)
{
    return control(get ? 0xA1 : 0x21, request, what << 8 | channel, entity << 8 | s_out.control_iface, data, len);
}

static esp_err_t set_alt(int alt)
{
    return control(0x01, REQ_SET_INTERFACE, alt, s_out.iface, NULL, 0);
}

static esp_err_t set_clock(void)
{
    uint32_t rate = UAC2_RATE;                  /* little-endian, as we are */
    if (!s_out.clock) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    esp_err_t err = class_request(false, REQ_CUR, CLOCK_RATE, 0, s_out.clock, &rate, 4);
    if (err != ESP_OK) {                        /* a fixed clock may refuse */
        rate = 0;
        err = class_request(true, REQ_CUR, CLOCK_RATE, 0, s_out.clock, &rate, 4);
        if (err == ESP_OK && rate != UAC2_RATE) {
            err = ESP_ERR_NOT_SUPPORTED;
        }
    }
    return err;
}

static void read_volume_range(void)
{
    s_min = s_max = 0;
    s_step = 1;
    if (!s_out.volume) {
        return;
    }
    int channel = __builtin_ctz(s_out.volume);
    uint8_t r[8];                               /* number of ranges, then min, max, step */
    if (class_request(true, REQ_RANGE, UNIT_VOLUME, channel, s_out.unit, r, sizeof(r)) == ESP_OK && (r[0] | r[1])) {
        s_min = r[2] | r[3] << 8;
        s_max = r[4] | r[5] << 8;
        int16_t step = r[6] | r[7] << 8;
        s_step = step > 0 ? step : 1;
    }
}

bool uac2_volume_range(int16_t *min, int16_t *max)
{
    *min = s_min;
    *max = s_max;
    return s_max > s_min;
}

esp_err_t uac2_set_volume(int16_t db)
{
    int v = db < s_min ? s_min : db > s_max ? s_max : db;
    int16_t set = s_min + (v - s_min) / s_step * s_step;
    /* the control for all channels, else each one */
    int channels = s_out.volume & 1 ? 1 : s_out.volume;
    esp_err_t err = ESP_OK;
    for (int ch = 0; ch < 3 && err == ESP_OK; ch++) {
        if (channels >> ch & 1) {
            err = class_request(false, REQ_CUR, UNIT_VOLUME, ch, s_out.unit, &set, 2);
        }
    }
    return err;
}

/* -------------------------------------------------------------- streaming */
static void fill(usb_transfer_t *t)
{
    size_t have = 0;
    while (have < PACKETS * PACKET_BYTES) {     /* twice when the queue wraps */
        size_t n = 0;
        void *p = xRingbufferReceiveUpTo(s_ring, &n, 0, PACKETS * PACKET_BYTES - have);
        if (!p) {
            break;
        }
        memcpy(t->data_buffer + have, p, n);
        vRingbufferReturnItem(s_ring, p);
        have += n;
    }
    memset(t->data_buffer + have, 0, PACKETS * PACKET_BYTES - have);
}

static void submit(usb_transfer_t *t)
{
    fill(t);
    s_in_flight++;
    if (usb_host_transfer_submit(t) != ESP_OK) {
        s_in_flight--;
    }
}

static void sent(usb_transfer_t *t)
{
    s_in_flight--;
    if (s_run && t->status != USB_TRANSFER_STATUS_NO_DEVICE && t->status != USB_TRANSFER_STATUS_CANCELED) {
        submit(t);
    }
}

esp_err_t uac2_start(void)
{
    s_run = true;
    for (int i = 0; i < TRANSFERS; i++) {
        submit(s_xfer[i]);
    }
    return s_in_flight ? ESP_OK : ESP_FAIL;
}

/* False if transfers are still out: they must not be freed */
static bool stop(void)
{
    s_run = false;
    if (s_claimed && s_in_flight) {
        usb_host_endpoint_halt(s_dev, s_out.ep);
        usb_host_endpoint_flush(s_dev, s_out.ep);
        for (int i = 0; i < 100 && s_in_flight; i++) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        if (!s_gone) {
            usb_host_endpoint_clear(s_dev, s_out.ep);
        }
    }
    return s_in_flight == 0;
}

esp_err_t uac2_restart(void)
{
    return stop() ? uac2_start() : ESP_ERR_TIMEOUT;
}

esp_err_t uac2_write(const void *pcm, size_t bytes, TickType_t wait)
{
    return xRingbufferSend(s_ring, pcm, bytes, wait) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

/* ----------------------------------------------------------- open and close */
void uac2_close(void)
{
    if (!s_dev) {
        return;
    }
    bool idle = stop();
    if (s_claimed) {
        set_alt(0);
        esp_err_t err = usb_host_interface_release(s_client, s_dev, s_out.iface);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "release: %s", esp_err_to_name(err));
        }
        s_claimed = false;
    }
    for (int i = 0; i < TRANSFERS; i++) {
        if (s_xfer[i] && idle) {
            usb_host_transfer_free(s_xfer[i]);
        }
        s_xfer[i] = NULL;
    }
    if (s_ring && idle) {
        vRingbufferDeleteWithCaps(s_ring);
    }
    s_ring = NULL;
    esp_err_t err = usb_host_device_close(s_client, s_dev);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "close: %s", esp_err_to_name(err));
    }
    s_dev = NULL;
}

static esp_err_t open_steps(uint8_t iface, size_t queue_bytes)
{
    const usb_config_desc_t *config;
    usb_device_info_t info;
    esp_err_t err = usb_host_get_active_config_descriptor(s_dev, &config);
    if (err == ESP_OK) {
        err = usb_host_device_info(s_dev, &info);
    }
    if (err != ESP_OK) {
        return err;
    }
    switch (uac2_parse(&s_out, (const uint8_t *)config, config->wTotalLength, iface)) {
    case UAC2_OK:
        break;
    case UAC2_NOT:
        return ESP_ERR_NOT_FOUND;
    case UAC2_NO_FORMAT:
        ESP_LOGE(TAG, "no 16-bit stereo");
        return ESP_ERR_NOT_SUPPORTED;
    case UAC2_OWN_CLOCK:
        ESP_LOGE(TAG, "the device runs on its own clock");
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (info.speed != USB_SPEED_FULL || s_out.packet < PACKET_BYTES) {
        ESP_LOGE(TAG, "speed %d, packets of %d bytes", info.speed, s_out.packet);
        return ESP_ERR_NOT_SUPPORTED;
    }

    s_ring = xRingbufferCreateWithCaps(queue_bytes, RINGBUF_TYPE_BYTEBUF, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_ring) {
        return ESP_ERR_NO_MEM;
    }
    for (int i = 0; i < TRANSFERS; i++) {
        err = usb_host_transfer_alloc(PACKETS * PACKET_BYTES, PACKETS, &s_xfer[i]);
        if (err != ESP_OK) {
            return err;
        }
        s_xfer[i]->device_handle = s_dev;
        s_xfer[i]->bEndpointAddress = s_out.ep;
        s_xfer[i]->callback = sent;
        s_xfer[i]->num_bytes = PACKETS * PACKET_BYTES;
        for (int p = 0; p < PACKETS; p++) {
            s_xfer[i]->isoc_packet_desc[p].num_bytes = PACKET_BYTES;
        }
    }
    err = usb_host_interface_claim(s_client, s_dev, s_out.iface, s_out.alt);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "claim: %s", esp_err_to_name(err));
        return err;
    }
    s_claimed = true;
    set_alt(0);                                 /* the clock is set with the stream off */
    err = set_clock();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "48 kHz: %s", esp_err_to_name(err));
        return err;
    }
    err = set_alt(s_out.alt);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "interface: %s", esp_err_to_name(err));
        return err;
    }
    uint8_t off = 0;
    for (int ch = 0; ch < 3; ch++) {
        if (s_out.mute >> ch & 1) {
            class_request(false, REQ_CUR, UNIT_MUTE, ch, s_out.unit, &off, 1);
        }
    }
    read_volume_range();
    ESP_LOGI(TAG, "interface %d-%d, endpoint %d, clock %d, volume unit %d", s_out.iface, s_out.alt, s_out.ep,
             s_out.clock, s_out.unit);
    return ESP_OK;
}

esp_err_t uac2_open(uint8_t addr, uint8_t iface, size_t queue_bytes)
{
    if (!s_client || s_dev || s_in_flight) {
        return s_client ? ESP_ERR_INVALID_STATE : ESP_ERR_NOT_FOUND;
    }
    s_gone = false;
    esp_err_t err = usb_host_device_open(s_client, addr, &s_dev);
    if (err != ESP_OK) {
        s_dev = NULL;
        return err;
    }
    err = open_steps(iface, queue_bytes);
    if (err != ESP_OK) {
        uac2_close();
    }
    return err;
}

static void on_client(const usb_host_client_event_msg_t *m, void *arg)
{
    if (m->event == USB_HOST_CLIENT_EVENT_DEV_GONE && m->dev_gone.dev_hdl == s_dev) {
        s_gone = true;
        s_run = false;
        s_gone_cb();
    }
}

static void client_task(void *arg)
{
    for (;;) {
        usb_host_client_handle_events(s_client, portMAX_DELAY);
    }
}

esp_err_t uac2_install(int priority, int core, void (*gone)(void))
{
    const usb_host_client_config_t cfg = {
        .max_num_event_msg = 5,
        .async = { .client_event_callback = on_client },
    };
    s_gone_cb = gone;
    s_control_done = xSemaphoreCreateBinary();
    if (!s_control_done) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = usb_host_transfer_alloc(sizeof(usb_setup_packet_t) + CONTROL_BYTES, 0, &s_control);
    if (err != ESP_OK) {
        return err;
    }
    usb_host_client_handle_t client;
    err = usb_host_client_register(&cfg, &client);
    if (err != ESP_OK) {
        return err;
    }
    s_client = client;
    if (xTaskCreatePinnedToCore(client_task, "uac2", 4096, NULL, priority, NULL, core) != pdPASS) {
        s_client = NULL;
        usb_host_client_deregister(client);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
