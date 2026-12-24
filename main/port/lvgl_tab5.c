/* LVGL draws strips in internal RAM; each is copied to the frame buffer that is
 * not on the screen. After an update's last strip the buffers are swapped
 * between two refreshes, so an update appears whole however long it took, and
 * the changed areas are copied over to the other buffer. */
#include "lvgl_tab5.h"
#include "../bsp/bsp_board.h"
#include "../ui/ui.h"
#include "serial_cmd.h"
#include <string.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"

#define STRIP_LINES 64

static unsigned s_px;

static uint32_t tick(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static uint16_t *s_fb[BSP_LCD_FBS];
static int s_back = 1;
static SemaphoreHandle_t s_refreshed;

#define MAX_AREAS 48
static lv_area_t s_area[MAX_AREAS];     /* copied to the back buffer in this update */
static int s_nareas;
static int s_prev_y1 = UI_H, s_prev_y2 = -1;    /* rows changed by the copying-over before it */

void *lvgl_tab5_front(void) { return s_fb[!s_back]; }

static bool IRAM_ATTR on_refreshed(esp_lcd_panel_handle_t p, esp_lcd_dpi_panel_event_data_t *e, void *ctx)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_refreshed, &woken);
    return woken == pdTRUE;
}

static void swap(esp_lcd_panel_handle_t panel)
{
    int y1 = UI_H, y2 = -1;
    for (int i = 0; i < s_nareas; i++) {
        y1 = LV_MIN(y1, s_area[i].y1);
        y2 = LV_MAX(y2, s_area[i].y2);
    }
    /* given a frame buffer, the driver only writes these rows back from the
       cache and shows that buffer from the next refresh on */
    esp_lcd_panel_draw_bitmap(panel, 0, LV_MIN(y1, s_prev_y1), UI_W, LV_MAX(y2, s_prev_y2) + 1, s_fb[s_back]);
    /* the first refresh to end after that is the old buffer's last */
    xSemaphoreTake(s_refreshed, 0);
    xSemaphoreTake(s_refreshed, pdMS_TO_TICKS(100));
    const uint16_t *front = s_fb[s_back];
    s_back = !s_back;
    for (int i = 0; i < s_nareas; i++) {
        const lv_area_t *a = &s_area[i];
        for (int y = a->y1; y <= a->y2; y++) {
            memcpy(&s_fb[s_back][y * UI_W + a->x1], &front[y * UI_W + a->x1], lv_area_get_width(a) * 2);
        }
    }
    s_prev_y1 = y1;
    s_prev_y2 = y2;
    s_nareas = 0;
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    if (!s_fb[s_back]) {        /* the display is off */
        lv_display_flush_ready(d);
        return;
    }
    int w = lv_area_get_width(a);
    s_px += lv_area_get_size(a);
    for (int y = a->y1; y <= a->y2; y++, px += w * 2) {
        memcpy(&s_fb[s_back][y * UI_W + a->x1], px, w * 2);
    }
    if (s_nareas < MAX_AREAS) {
        s_area[s_nareas++] = *a;
    } else {
        s_area[0] = (lv_area_t){ 0, 0, UI_W - 1, UI_H - 1 };
        s_nareas = 1;
    }
    if (lv_display_flush_is_last(d)) {
        swap(lv_display_get_user_data(d));
    }
    lv_display_flush_ready(d);
}

/* screen updates since the last call: how many, the slowest, pixels in the largest */
static volatile unsigned s_frames, s_slowest_ms, s_most_px, s_full;

void lvgl_tab5_stats(unsigned *frames, unsigned *slowest_ms, unsigned *most_px, unsigned *full)
{
    *full = s_full;
    *frames = s_frames;
    *slowest_ms = s_slowest_ms;
    *most_px = s_most_px;
    s_frames = s_slowest_ms = s_most_px = s_full = 0;
}

static void refresh_event(lv_event_t *e)
{
    static int64_t t0;
    if (lv_event_get_code(e) == LV_EVENT_RENDER_START) {
        t0 = esp_timer_get_time();
        s_px = 0;
    } else {
        unsigned ms = (unsigned)((esp_timer_get_time() - t0) / 1000);
        s_frames++;
        s_full += s_px >= UI_W * UI_H;
        s_slowest_ms = ms > s_slowest_ms ? ms : s_slowest_ms;
        s_most_px = s_px > s_most_px ? s_px : s_most_px;
    }
}

static void touch_read(lv_indev_t *in, lv_indev_data_t *data)
{
    static bsp_touch_point_t last;
    static bool down;
    bsp_touch_point_t p[1];
    int n = bsp_touch_read_points(p, 1);
    if (n >= 0) {               /* -1: no new report, keep the last */
        down = n > 0;
        if (down) {
            last = p[0];
        }
    }
    int x, y;
    static bool scripted;
    if (serial_touch(&x, &y)) {
        last.x = x;
        last.y = y;
        down = scripted = true;
    } else if (scripted) {
        down = scripted = false;
    }
    data->point.x = last.x;
    data->point.y = last.y;
    data->state = ui_touch_activity(down) && down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void attach(esp_lcd_panel_handle_t panel)
{
    ESP_ERROR_CHECK(esp_lcd_dpi_panel_get_frame_buffer(panel, BSP_LCD_FBS, (void **)&s_fb[0], (void **)&s_fb[1]));
    const esp_lcd_dpi_panel_event_callbacks_t cbs = { .on_frame_buf_complete = on_refreshed };
    ESP_ERROR_CHECK(esp_lcd_dpi_panel_register_event_callbacks(panel, &cbs, NULL));
}

void lvgl_tab5_sleep(void)
{
    /* the title goes on scrolling: do not draw it */
    lv_display_enable_invalidation(lv_display_get_default(), false);
    if (bsp_display_can_switch_off()) {
        s_fb[0] = s_fb[1] = NULL;
        bsp_display_off();
    }
}

void lvgl_tab5_wake(void)
{
    lv_display_t *d = lv_display_get_default();
    lv_display_enable_invalidation(d, true);
    lv_obj_invalidate(lv_display_get_screen_active(d));
    if (s_fb[0]) {              /* it stayed on */
        lv_refr_now(d);
        return;
    }
    esp_lcd_panel_handle_t panel;
    esp_err_t err = bsp_display_new(&panel);
    if (err != ESP_OK) {
        /* dark until the next blanking and touch */
        ESP_LOGE("lvgl", "display did not come back: %s", esp_err_to_name(err));
        return;
    }
    /* a new panel shows buffer 0 */
    s_back = 1;
    s_nareas = 0;
    s_prev_y1 = UI_H;
    s_prev_y2 = -1;
    attach(panel);
    lv_display_set_user_data(d, panel);
    lv_refr_now(d);
}

void lvgl_tab5_init(esp_lcd_panel_handle_t panel)
{
    lv_init();
    lv_tick_set_cb(tick);
    s_refreshed = xSemaphoreCreateBinary();
    attach(panel);
    size_t size = UI_W * STRIP_LINES * 2;
    void *buf = heap_caps_aligned_alloc(64, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf) {
        ESP_LOGW("lvgl", "strip buffer goes to PSRAM");
        buf = heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM);
    }
    lv_display_t *d = lv_display_create(UI_W, UI_H);
    lv_display_set_user_data(d, panel);
    lv_display_set_flush_cb(d, flush);
    lv_display_add_event_cb(d, refresh_event, LV_EVENT_RENDER_START, NULL);
    lv_display_add_event_cb(d, refresh_event, LV_EVENT_REFR_READY, NULL);
    lv_display_set_buffers(d, buf, NULL, size, LV_DISPLAY_RENDER_MODE_PARTIAL);
    if (bsp_touch_init() == ESP_OK) {
        lv_indev_t *in = lv_indev_create();
        lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(in, touch_read);
        lv_timer_set_period(lv_indev_get_read_timer(in), 15);
        lv_indev_set_scroll_limit(in, 14);
    }
}
