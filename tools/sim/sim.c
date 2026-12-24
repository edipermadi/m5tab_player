/*
 * sim DIR [commands...]      DIR stands in for the SD card
 *
 * Without commands: a window; the mouse is the finger. With commands (no
 * window), they run in turn and the program ends:
 *   wait MS | tap X Y | hold X Y | drag X Y X2 Y2 | shot FILE.ppm | status
 */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "lvgl.h"
#include "platform.h"
#include "player.h"
#include "playlist.h"
#include "../../main/ui/ui.h"

static uint16_t s_fb[UI_W * UI_H];
static bool s_dirty, s_down;
static int s_x, s_y, s_vol = 60, s_bright = 100;
static SDL_AudioDeviceID s_dev;
static uint32_t s_rate;
static char s_settings[600];

uint32_t plat_ms(void) { return SDL_GetTicks(); }
void plat_sleep_ms(int ms) { SDL_Delay(ms); }

typedef struct { void (*fn)(void *); void *arg; } start_t;
static int run_thread(void *p)
{
    start_t s = *(start_t *)p;
    free(p);
    s.fn(s.arg);
    return 0;
}
bool plat_thread(void (*fn)(void *), void *arg, const char *name, thread_kind_t kind)
{
    start_t *s = malloc(sizeof(*s));
    *s = (start_t){ fn, arg };
    SDL_Thread *t = SDL_CreateThread(run_thread, name, s);
    SDL_DetachThread(t);
    return t != NULL;
}

bool audio_out_set_rate(uint32_t hz)
{
    if (hz == s_rate) {
        return true;
    }
    if (s_dev) {
        SDL_CloseAudioDevice(s_dev);
    }
    SDL_AudioSpec want = { .freq = hz, .format = AUDIO_S16SYS, .channels = 2, .samples = 1024 };
    s_dev = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0);
    SDL_PauseAudioDevice(s_dev, 0);
    s_rate = hz;
    return s_dev != 0;
}
int audio_out_latency(void) { return s_dev ? SDL_GetQueuedAudioSize(s_dev) / 4 : 0; }
void audio_out_write(const int16_t *p, int n)
{
    int16_t out[2 * 8192];
    for (int i = 0; i < 2 * n; i++) {
        out[i] = p[i] * s_vol / 100;
    }
    while (audio_out_latency() > 7680) {
        SDL_Delay(2);
    }
    SDL_QueueAudio(s_dev, out, n * 4);
}
void audio_out_volume(int v) { s_vol = v; }
void audio_out_sleep(void) {}
bool audio_out_usb(void) { return getenv("SIM_USB") != NULL; }
int plat_volume_keys(void) { return 0; }
int plat_play_key(void) { return 0; }
int plat_track_keys(void) { return 0; }
void plat_brightness(int p) { s_bright = p; }
void plat_power_off(void) { printf("power off\n"); exit(0); }
int plat_battery(bool *c) { *c = !plat_on_battery(); return 87; }
bool plat_on_battery(void) { return getenv("SIM_UNPLUGGED") != NULL; }
bool plat_settings_load(void *b, size_t n)
{
    FILE *f = fopen(s_settings, "rb");
    bool ok = f && fread(b, 1, n, f) == n;
    if (f) {
        fclose(f);
    }
    return ok;
}
void plat_settings_save(const void *b, size_t n)
{
    FILE *f = fopen(s_settings, "wb");
    if (f) {
        fwrite(b, 1, n, f);
        fclose(f);
    }
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    int w = lv_area_get_width(a);
    for (int y = a->y1; y <= a->y2; y++, px += w * 2) {
        memcpy(&s_fb[y * UI_W + a->x1], px, w * 2);
    }
    s_dirty = true;
    lv_display_flush_ready(d);
}
static void touch(lv_indev_t *in, lv_indev_data_t *data)
{
    data->point.x = s_x;
    data->point.y = s_y;
    data->state = ui_touch_activity(s_down) && s_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void run_for(int ms)
{
    uint32_t end = plat_ms() + ms;
    while ((int32_t)(end - plat_ms()) > 0) {
        lv_timer_handler();
        SDL_Delay(3);
    }
}

static void shot(const char *path)
{
    FILE *f = fopen(path, "wb");
    fprintf(f, "P6 %d %d 255\n", UI_W, UI_H);
    for (int i = 0; i < UI_W * UI_H; i++) {
        uint16_t v = s_fb[i];
        fputc((v >> 11) * 255 / 31, f);
        fputc((v >> 5 & 63) * 255 / 63, f);
        fputc((v & 31) * 255 / 31, f);
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: sim DIR [commands]\n");
        return 2;
    }
    bool script = argc > 2;
    SDL_Init(SDL_INIT_AUDIO | SDL_INIT_TIMER | (script ? 0 : SDL_INIT_VIDEO));
    static char list[600], music[600];
    struct stat st;
    snprintf(list, sizeof(list), "%s/tabamp.m3u8", argv[1]);
    snprintf(s_settings, sizeof(s_settings), "%s/.sim-settings", argv[1]);
    snprintf(music, sizeof(music), "%s/Music", argv[1]);
    if (stat(music, &st) != 0) {
        strcpy(music, argv[1]);
    }
    lv_init();
    lv_tick_set_cb(plat_ms);
    static uint8_t buf[UI_W * 64 * 2] __attribute__((aligned(64)));
    lv_display_t *d = lv_display_create(UI_W, UI_H);
    lv_display_set_flush_cb(d, flush);
    lv_display_set_buffers(d, buf, NULL, sizeof(buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, touch);
    lv_timer_set_period(lv_indev_get_read_timer(in), 15);
    player_init(list, music);
    ui_start(argv[1]);

    if (script) {
        for (int i = 2; i < argc; i++) {
#define ARG() (i + 1 < argc ? argv[++i] : "0")
            const char *c = argv[i];
            if (!strcmp(c, "wait")) {
                run_for(atoi(ARG()));
            } else if (!strcmp(c, "shot")) {
                shot(ARG());
            } else if (!strcmp(c, "status")) {
                static player_status_t s;
                player_status(&s);
                printf("state=%d pos=%d dur=%d kbps=%d cur=%d n=%d errors=%u title=%s\n", s.state, s.pos_ms,
                       s.info.duration_ms, s.kbps, pl_current(), pl_count(), s.errors, s.title);
            } else {
                bool drag = !strcmp(c, "drag");
                int x = s_x = atoi(ARG()), y = s_y = atoi(ARG()), x2 = drag ? atoi(ARG()) : x, y2 = drag ? atoi(ARG()) : y;
                s_down = true;
                run_for(!strcmp(c, "hold") ? 700 : 60);
                for (int k = 1; drag && k <= 10; k++) {
                    s_x = x + (x2 - x) * k / 10;
                    s_y = y + (y2 - y) * k / 10;
                    run_for(30);
                }
                s_down = false;
                run_for(60);
            }
        }
        fflush(stdout);
        _exit(0);
    }
    SDL_Window *w = SDL_CreateWindow("TabAmp", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, UI_W / 2, UI_H / 2, SDL_WINDOW_RESIZABLE);
    SDL_Renderer *r = SDL_CreateRenderer(w, -1, 0);
    SDL_RenderSetLogicalSize(r, UI_W, UI_H);
    SDL_Texture *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, UI_W, UI_H);
    for (;;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) {
                _exit(0);
            } else if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) {
                s_down = e.type == SDL_MOUSEBUTTONDOWN;
                s_x = e.button.x; s_y = e.button.y;
            } else if (e.type == SDL_MOUSEMOTION) {
                s_x = e.motion.x; s_y = e.motion.y;
            }
        }
        lv_timer_handler();
        if (s_dirty) {
            s_dirty = false;
            SDL_UpdateTexture(t, NULL, s_fb, UI_W * 2);
        }
        SDL_SetTextureColorMod(t, 55 + s_bright * 2, 55 + s_bright * 2, 55 + s_bright * 2);
        SDL_RenderClear(r);
        if (s_bright) {
            SDL_RenderCopy(r, t, NULL, NULL);
        }
        SDL_RenderPresent(r);
        SDL_Delay(4);
    }
}
