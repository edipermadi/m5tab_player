/*
 * Commands on the USB Serial/JTAG console, one per line, for testing:
 *   shot         the screen, as SHOT: lines (tools/screenshot.py makes a PNG)
 *   status       player, memory, stacks
 *   draw         screen updates since the last "draw"
 *   tasks        CPU time by task over one second
 *   power        CPU clock, battery, and the average battery drain in each
 *                state while unplugged since the start
 *   dark         screen off now, without waiting for the minute
 *   tap X Y      touch the screen there
 *   hold X Y     a long press
 *   drag X Y X2 Y2
 *   ls [DIR]     files on the card
 * The screenshot part is m5tab_reader's (ROM miniz deflate, base64 lines).
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_heap_caps.h"
#include "esp_private/esp_clk.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "miniz.h"
#include "hal/usb_serial_jtag_ll.h"
#include "../core/platform.h"
#include "../core/player.h"
#include "../core/playlist.h"
#include "../ui/ui.h"
#include "../bsp/bsp_board.h"
#include "lvgl_tab5.h"
#include "plat_tab5.h"
#include "serial_cmd.h"
#include "usb_audio.h"

static const char *TAG = "serial";

/* a scripted touch, played back by the UI's touch reader */
static volatile struct { int x1, y1, x2, y2, ms; } s_touch;
static volatile bool s_touching;

bool serial_touch(int *x, int *y)
{
    static uint32_t t0;
    static bool started;
    if (!s_touching) {
        return false;
    }
    uint32_t now = plat_ms();
    if (!started) {
        started = true;
        t0 = now;
    }
    int t = now - t0, ms = s_touch.ms;
    if (t > ms) {
        started = s_touching = false;
        return false;
    }
    *x = s_touch.x1 + (s_touch.x2 - s_touch.x1) * t / ms;
    *y = s_touch.y1 + (s_touch.y2 - s_touch.y1) * t / ms;
    return true;
}

#define B64_LINE 96     /* base64 characters a SHOT: line (from 72 bytes) */

typedef struct {
    uint8_t *d;
    size_t n, cap;
    bool ok;
} obuf_t;

static mz_bool put_buf(const void *p, int len, void *user)
{
    obuf_t *o = user;
    if (o->n + len > o->cap) {
        size_t cap = o->cap ? o->cap * 2 : 256 * 1024;
        while (o->n + len > cap) {
            cap *= 2;
        }
        uint8_t *d = heap_caps_realloc(o->d, cap, MALLOC_CAP_SPIRAM);
        if (!d) {
            o->ok = false;
            return MZ_FALSE;
        }
        o->d = d;
        o->cap = cap;
    }
    memcpy(o->d + o->n, p, len);
    o->n += len;
    return MZ_TRUE;
}

static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
        }
    }
    return ~c;
}

static void b64_line(const uint8_t *p, size_t n, char *out)
{
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *o = out;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = p[i] << 16;
        if (i + 1 < n) {
            v |= p[i + 1] << 8;
        }
        if (i + 2 < n) {
            v |= p[i + 2];
        }
        *o++ = A[(v >> 18) & 63];
        *o++ = A[(v >> 12) & 63];
        *o++ = i + 1 < n ? A[(v >> 6) & 63] : '=';
        *o++ = i + 2 < n ? A[v & 63] : '=';
    }
    *o = 0;
}

static void screenshot(void)
{
    void *fb = lvgl_tab5_front();
    if (!fb) {
        printf("SHOT-ERROR no screen yet\n");
        return;
    }
    const size_t raw = (size_t)UI_W * UI_H * 2;
    int64_t t0 = esp_timer_get_time();
    /* a copy first, so a redraw meanwhile does not tear it */
    uint8_t *snap = heap_caps_malloc(raw, MALLOC_CAP_SPIRAM);
    tdefl_compressor *c = heap_caps_malloc(sizeof(tdefl_compressor), MALLOC_CAP_SPIRAM);
    obuf_t o = { .ok = true };
    if (!snap || !c) {
        printf("SHOT-ERROR out of memory\n");
        goto done;
    }
    memcpy(snap, fb, raw);
    /* zlib stream, 32 probes: a page of text or a picture in a second or so */
    /* in pieces, letting the idle task in between: one call for the whole
       screen held CPU 0 for seconds and set off the task watchdog, whose
       report then landed in the middle of the data */
    bool ok = tdefl_init(c, put_buf, &o, TDEFL_WRITE_ZLIB_HEADER | 32) == TDEFL_STATUS_OKAY;
    for (size_t at = 0; ok && at < raw; at += 64 * 1024) {
        size_t k = raw - at < 64 * 1024 ? raw - at : 64 * 1024;
        bool last = at + k >= raw;
        tdefl_status st = tdefl_compress_buffer(c, snap + at, k, last ? TDEFL_FINISH : TDEFL_NO_FLUSH);
        ok = o.ok && (last ? st == TDEFL_STATUS_DONE : st == TDEFL_STATUS_OKAY);
        vTaskDelay(1);
    }
    if (!ok) {
        printf("SHOT-ERROR compression failed\n");
        goto done;
    }
    int64_t t1 = esp_timer_get_time();
    uint32_t crc = crc32_of(o.d, o.n);

    char line[B64_LINE + 8];
    flockfile(stdout);  /* keep the block together: logs wait */
    printf("\nSHOT-BEGIN %d %d rgb565le zlib %u %u %08lx\n", UI_W, UI_H, (unsigned)raw,
           (unsigned)o.n, (unsigned long)crc);
    for (size_t i = 0; i < o.n; i += B64_LINE / 4 * 3) {
        size_t k = o.n - i < B64_LINE / 4 * 3 ? o.n - i : B64_LINE / 4 * 3;
        b64_line(o.d + i, k, line);
        printf("SHOT:%s\n", line);
        if ((i / (B64_LINE / 4 * 3)) % 32 == 31) {
            /* the console write spins while the USB buffer is full: let
               the idle task run, or the task watchdog cuts in mid-line */
            fflush(stdout);
            vTaskDelay(1);
        }
    }
    printf("SHOT-END\n");
    fflush(stdout);
    funlockfile(stdout);
    ESP_LOGI(TAG, "%u bytes -> %u compressed in %d ms, sent in %d ms", (unsigned)raw, (unsigned)o.n,
             (int)((t1 - t0) / 1000), (int)((esp_timer_get_time() - t1) / 1000));

done:
    heap_caps_free(snap);
    heap_caps_free(c);
    heap_caps_free(o.d);
}

static void status(void)
{
    static player_status_t st;
    static const char *const names[] = { "stopped", "playing", "paused" };
    player_status(&st);
    printf("STATUS %s pos=%d dur=%d kbps=%d rate=%d ch=%d codec=%s cur=%d/%d errors=%u scanning=%d out=%s title=\"%s\"\n",
           names[st.state], st.pos_ms, st.info.duration_ms, st.kbps, st.info.rate, st.info.channels,
           st.info.codec ? st.info.codec : "-", pl_current() + 1, pl_count(), st.errors, st.scanning,
           usb_audio_active() ? "usb" : "board", st.title);
    printf("MEM internal=%uK (min %uK) psram=%uK stack-left audio=%u worker=%u ui=%u underruns=%u\n",
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >> 10),
           (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) >> 10),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >> 10),
           plat_tasks[0] ? (unsigned)uxTaskGetStackHighWaterMark(plat_tasks[0]) : 0,
           plat_tasks[1] ? (unsigned)uxTaskGetStackHighWaterMark(plat_tasks[1]) : 0,
           xTaskGetHandle("ui") ? (unsigned)uxTaskGetStackHighWaterMark(xTaskGetHandle("ui")) : 0, plat_underruns());
}

static void draw_stats(void)
{
    unsigned n, ms, px, full;
    lvgl_tab5_stats(&n, &ms, &px, &full);
    printf("DRAW frames=%u slowest=%ums largest=%u px whole-screen=%u\n", n, ms, px, full);
}

static void tasks(void)
{
    enum { MAX = 32 };
    static TaskStatus_t a[MAX], b[MAX];
    configRUN_TIME_COUNTER_TYPE ta, tb;
    int na = uxTaskGetSystemState(a, MAX, &ta);
    vTaskDelay(pdMS_TO_TICKS(1000));
    int nb = uxTaskGetSystemState(b, MAX, &tb);
    for (int i = 0; i < nb; i++) {
        for (int j = 0; j < na; j++) {
            if (a[j].xHandle == b[i].xHandle) {
                unsigned pm = (unsigned)((uint64_t)(b[i].ulRunTimeCounter - a[j].ulRunTimeCounter) * 1000 / (tb - ta));
                if (pm) {
                    printf("TASK %-12s %3u.%u%% of a core\n", b[i].pcTaskName, pm / 10, pm % 10);
                }
            }
        }
    }
}

static void power(void)
{
    bsp_battery_t b = { 0 };
    esp_err_t err = bsp_battery_read(&b);
    printf("POWER cpu=%d MHz screen=%s codec=%s battery=%s %d mV/cell %d mA\n", esp_clk_cpu_freq() / 1000000,
           lvgl_tab5_front() ? "on" : "off", plat_board_sound() ? "on" : "off", err == ESP_OK ? "ok" : esp_err_to_name(err), b.cell_mv, b.current_ma);
    plat_drain_print();
}

static void ls(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int n = 0;
    while (d && (e = readdir(d)) && n++ < 60) {
        printf("LS %s%s\n", e->d_name, e->d_type == DT_DIR ? "/" : "");
    }
    if (d) {
        closedir(d);
    }
    printf("LS-END %d\n", n);
}

static void touch(int x1, int y1, int x2, int y2, int ms)
{
    s_touch.x1 = x1; s_touch.y1 = y1; s_touch.x2 = x2; s_touch.y2 = y2; s_touch.ms = ms;
    s_touching = true;
}

static void run(const char *cmd)
{
    int a, b, c, d;
    if (strcmp(cmd, "screenshot") == 0 || strcmp(cmd, "shot") == 0) {
        screenshot();
    } else if (strcmp(cmd, "status") == 0) {
        status();
    } else if (strcmp(cmd, "draw") == 0) {
        draw_stats();
    } else if (strcmp(cmd, "tasks") == 0) {
        tasks();
    } else if (strcmp(cmd, "power") == 0) {
        power();
    } else if (strcmp(cmd, "dark") == 0) {
        ui_dark_now();
    } else if (sscanf(cmd, "tap %d %d", &a, &b) == 2) {
        touch(a, b, a, b, 80);
    } else if (sscanf(cmd, "hold %d %d", &a, &b) == 2) {
        touch(a, b, a, b, 700);
    } else if (sscanf(cmd, "drag %d %d %d %d", &a, &b, &c, &d) == 4) {
        touch(a, b, c, d, 400);
    } else if (strncmp(cmd, "ls", 2) == 0) {
        ls(cmd[2] == ' ' ? cmd + 3 : "/sdcard");
    } else if (cmd[0]) {
        printf("commands: shot, status, draw, tasks, power, dark, tap X Y, hold X Y, drag X Y X2 Y2, ls [DIR]\n");
    }
}

static void console_task(void *arg)
{
    char line[300];
    size_t n = 0;
    for (;;) {
        uint8_t ch;
        if (usb_serial_jtag_read_bytes(&ch, 1, portMAX_DELAY) != 1) {
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            line[n] = 0;
            run(line);
            n = 0;
        } else if (n + 1 < sizeof(line)) {
            line[n++] = ch;
        }
    }
}

void serial_cmd_start(void)
{
    usb_serial_jtag_driver_config_t cfg = {
        .tx_buffer_size = 4096,
        .rx_buffer_size = 256,
    };
    /* esptool's stub leaves its transmit interrupt enabled, and the USB resets it
       does do not clear that: the driver would hang in an interrupt storm */
    usb_serial_jtag_ll_disable_intr_mask(UINT32_MAX);
    if (usb_serial_jtag_driver_install(&cfg) != ESP_OK) {
        ESP_LOGE(TAG, "USB Serial/JTAG driver not installed: no serial commands");
        return;
    }
    /* the console (logs, printf) now goes through the driver too */
    usb_serial_jtag_vfs_use_driver();
    /* the ROM deflate builds its Huffman tables on the stack */
    xTaskCreatePinnedToCore(console_task, "console", 16384, NULL, 2, NULL, 0);
}
