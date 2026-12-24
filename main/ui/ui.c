/*
 * The player's face: three stacked "windows" after Winamp 2 - main, equalizer
 * and playlist - drawn from scratch at finger size for a 720x1280 portrait
 * panel. No Winamp artwork is used.
 */
#include "ui.h"
#include "lvgl.h"
#include "../core/dsp.h"
#include "../core/platform.h"
#include "../core/player.h"
#include "../core/playlist.h"
#include "../core/text.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

LV_FONT_DECLARE(font_text)
LV_FONT_DECLARE(font_small)

#define C_BODY    0x31314A
#define C_LIGHT   0x6B6B8C
#define C_DARK    0x12121F
#define C_BTN     0xA9B0C0
#define C_BTN_HI  0xE8ECF4
#define C_BTN_LO  0x565C6E
#define C_INK     0x20222E
#define C_GOLD    0xD8C078
#define C_LED     0x00E810
#define C_LED_OFF 0x0A2A0E
#define C_SEL     0x0000C6
#define C_WHITE   0xFFFFFF

#define MAIN_H    472
#define EQ_H      308
#define TITLE_H   48
#define ROW_H     54
#define PL_BAR_H  80
#define VIS_W     288
#define VIS_H     104
#define VIS_BARS  24
#define GRAPH_W   300
#define GRAPH_H   40

typedef struct {
    uint32_t magic;
    dsp_params_t eq;
    int8_t volume, brightness;
    uint8_t shuffle, repeat;
    uint8_t panel;              /* panel_t */
    uint8_t scope;
    /* added later: older saves end here */
    dfx_params_t dfx;
} settings_t;
typedef enum { PANEL_NONE, PANEL_EQ, PANEL_DFX } panel_t;
typedef struct { uint32_t magic; dsp_params_t eq; int8_t b[2]; uint8_t c[4]; } settings_v1_t;
#define SET_MAGIC 0x54414D33

static settings_t s_set = {
    .magic = SET_MAGIC, .volume = 60, .brightness = 70, .repeat = REPEAT_ALL, .panel = PANEL_EQ,
    .dfx = { .amount = { 5, 2, 4, 5, 5 } },
};
static bool s_set_dirty;
static uint32_t s_set_at;

static player_status_t s_st;
static const char *s_root;
static bool s_remaining;                /* time display counts down */

static lv_obj_t *o_scr, *o_main, *o_eq, *o_dfx, *o_pl;
static lv_obj_t *o_time, *o_title, *o_kbps, *o_khz, *o_stereo, *o_vis, *o_seek, *o_batt, *o_usb;
static lv_obj_t *o_eq_led, *o_graph, *o_shuf, *o_rep, *o_eqbtn, *o_filesbtn;
static lv_obj_t *o_vol, *o_bal, *o_scroll, *o_rows, *o_pl_info, *o_b1, *o_b2, *o_b3;
static lv_obj_t *o_menu;
static lv_obj_t *o_band[EQ_BANDS + 1];  /* 0 = preamp */
static lv_obj_t *o_dfx_led, *o_dfxbtn, *o_fx[DFX_COUNT];

static uint32_t s_msg_until;            /* the title shows a message until then */

/* the folder shown in the file browser */
typedef struct { char *name; bool dir; } file_t;
static bool s_browse;
static char s_dir[512];
static file_t *s_files;
static int s_nfiles;

static void set_dirty(void)
{
    s_set_dirty = true;
    s_set_at = plat_ms();
}

/* --------------------------------------------------------------- drawing */
static void fill(lv_layer_t *l, int x1, int y1, int x2, int y2, uint32_t c)
{
    if (x2 < x1 || y2 < y1) {
        return;
    }
    lv_draw_fill_dsc_t d;
    lv_draw_fill_dsc_init(&d);
    d.color = lv_color_hex(c);
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_fill(l, &d, &a);
}

static void bevel(lv_layer_t *l, const lv_area_t *a, uint32_t face, uint32_t hi, uint32_t lo, int w)
{
    fill(l, a->x1, a->y1, a->x2, a->y1 + w - 1, hi);
    fill(l, a->x1, a->y1 + w, a->x1 + w - 1, a->y2, hi);
    fill(l, a->x1 + w, a->y2 - w + 1, a->x2, a->y2, lo);
    fill(l, a->x2 - w + 1, a->y1 + w, a->x2, a->y2 - w, lo);
    fill(l, a->x1 + w, a->y1 + w, a->x2 - w, a->y2 - w, face);
}

static void triangle(lv_layer_t *l, int x1, int y1, int x2, int y2, int x3, int y3, uint32_t c)
{
    lv_draw_triangle_dsc_t d;
    lv_draw_triangle_dsc_init(&d);
    d.color = lv_color_hex(c);
    d.opa = LV_OPA_COVER;
    d.p[0].x = x1; d.p[0].y = y1;
    d.p[1].x = x2; d.p[1].y = y2;
    d.p[2].x = x3; d.p[2].y = y3;
    lv_draw_triangle(l, &d);
}

static void text(lv_layer_t *l, const lv_font_t *f, const char *s, int x1, int y1, int x2, int y2, uint32_t c, lv_text_align_t al)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = f;
    d.color = lv_color_hex(c);
    d.align = al;
    d.text = s;
    d.text_local = 1;
    d.flag = LV_TEXT_FLAG_EXPAND;
    int h = lv_font_get_line_height(f);
    lv_area_t a = { x1, (y1 + y2 + 1 - h) / 2, x2, 0 };
    a.y2 = a.y1 + h - 1;
    if (al != LV_TEXT_ALIGN_LEFT) {
        /* EXPAND lays out from the left edge: place it by hand */
        lv_point_t sz;
        lv_text_get_size(&sz, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
        a.x1 = al == LV_TEXT_ALIGN_RIGHT ? x2 - sz.x : (x1 + x2 - sz.x) / 2;
        d.align = LV_TEXT_ALIGN_LEFT;
    }
    lv_draw_label(l, &d, &a);
}

/* ------------------------------------------------------------ containers */
static lv_obj_t *plain(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static void window_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *l = lv_event_get_layer(e);
    const char *name = lv_event_get_user_data(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    bevel(l, &a, C_BODY, C_LIGHT, C_DARK, 3);
    /* title bar: gold rules either side of the name */
    int y = a.y1 + TITLE_H / 2, cx = (a.x1 + a.x2) / 2;
    int side = o == o_main ? 150 : o == o_pl ? 20 : 116;
    if (o == o_pl && s_browse) {
        name = "FILES ON CARD";
    }
    lv_point_t sz;
    lv_text_get_size(&sz, name, &font_text, 2, 0, LV_COORD_MAX, 0);
    for (int i = -1; i <= 1; i += 2) {
        fill(l, a.x1 + side, y + i * 6 - 1, cx - sz.x / 2 - 16, y + i * 6 + 1, C_GOLD);
        fill(l, cx + sz.x / 2 + 16, y + i * 6 - 1, a.x2 - side, y + i * 6 + 1, C_GOLD);
    }
    text(l, &font_text, name, a.x1, a.y1, a.x2, a.y1 + TITLE_H, C_WHITE, LV_TEXT_ALIGN_CENTER);
}

static lv_obj_t *window(int y, int h, const char *name)
{
    lv_obj_t *o = plain(o_scr, 0, y, UI_W, h);
    lv_obj_add_event_cb(o, window_draw, LV_EVENT_DRAW_MAIN, (void *)name);
    return o;
}

static void well_draw(lv_event_t *e)
{
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target(e), &a);
    bevel(lv_event_get_layer(e), &a, 0x000000, C_DARK, C_LIGHT, 2);
}

/* a sunken black display */
static lv_obj_t *well(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = plain(parent, x, y, w, h);
    lv_obj_add_event_cb(o, well_draw, LV_EVENT_DRAW_MAIN, NULL);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *f, uint32_t c, int x, int y, const char *s)
{
    lv_obj_t *o = lv_label_create(parent);
    lv_obj_set_style_text_font(o, f, 0);
    lv_obj_set_style_text_color(o, lv_color_hex(c), 0);
    lv_obj_set_pos(o, x, y);
    lv_label_set_text(o, s);
    return o;
}

/* only redraw when the text changes */
static void set_text(lv_obj_t *o, const char *s)
{
    if (strcmp(lv_label_get_text(o), s) != 0) {
        lv_label_set_text(o, s);
    }
}

/* --------------------------------------------------------------- buttons */
typedef enum { I_TEXT, I_PREV, I_PLAY, I_PAUSE, I_STOP, I_NEXT, I_EJECT, I_POWER, I_SUN } icon_t;
typedef struct {
    icon_t icon;
    const char *text;
    bool led, on, dark;         /* led: has a lamp; dark: title-bar style */
} btn_t;

static void button_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *l = lv_event_get_layer(e);
    const btn_t *b = lv_obj_get_user_data(o);
    bool down = lv_obj_has_state(o, LV_STATE_PRESSED);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    uint32_t face = b->dark ? C_BODY : C_BTN, ink = b->dark ? C_GOLD : C_INK;
    uint32_t hi = b->dark ? C_LIGHT : C_BTN_HI, lo = b->dark ? C_DARK : C_BTN_LO;
    fill(l, a.x1, a.y1, a.x2, a.y2, 0x000000);
    lv_area_t in = { a.x1 + 1, a.y1 + 1, a.x2 - 1, a.y2 - 1 };
    bevel(l, &in, face, down ? lo : hi, down ? hi : lo, 3);
    int d = down ? 2 : 0;
    int cx = (a.x1 + a.x2) / 2 + d, cy = (a.y1 + a.y2) / 2 + d;
    int r = (lv_area_get_height(&a) < 60 ? 9 : 15);
    switch (b->icon) {
    case I_PREV:
        fill(l, cx - r - 4, cy - r, cx - r + 1, cy + r, ink);
        triangle(l, cx + r, cy - r, cx + r, cy + r, cx - r + 2, cy, ink);
        break;
    case I_NEXT:
        fill(l, cx + r - 1, cy - r, cx + r + 4, cy + r, ink);
        triangle(l, cx - r, cy - r, cx - r, cy + r, cx + r - 2, cy, ink);
        break;
    case I_PLAY:
        triangle(l, cx - r + 3, cy - r - 2, cx - r + 3, cy + r + 2, cx + r + 3, cy, ink);
        break;
    case I_PAUSE:
        fill(l, cx - r + 2, cy - r, cx - 4, cy + r, ink);
        fill(l, cx + 4, cy - r, cx + r - 2, cy + r, ink);
        break;
    case I_STOP:
        fill(l, cx - r + 1, cy - r + 1, cx + r - 1, cy + r - 1, ink);
        break;
    case I_EJECT:
        triangle(l, cx - r - 2, cy + 3, cx + r + 2, cy + 3, cx, cy - r, ink);
        fill(l, cx - r - 1, cy + 8, cx + r + 1, cy + 13, ink);
        break;
    case I_POWER: {
        lv_draw_arc_dsc_t ad;
        lv_draw_arc_dsc_init(&ad);
        ad.center.x = cx; ad.center.y = cy + 1;
        ad.radius = 11; ad.width = 3;
        ad.start_angle = 310; ad.end_angle = 230;
        ad.color = lv_color_hex(ink);
        lv_draw_arc(l, &ad);
        fill(l, cx - 1, cy - 12, cx + 1, cy - 1, ink);
        break;
    }
    case I_SUN: {
        lv_draw_arc_dsc_t ad;
        lv_draw_arc_dsc_init(&ad);
        ad.center.x = cx; ad.center.y = cy;
        ad.radius = 6; ad.width = 6;
        ad.start_angle = 0; ad.end_angle = 360;
        ad.color = lv_color_hex(ink);
        lv_draw_arc(l, &ad);
        fill(l, cx - 1, cy - 13, cx + 1, cy - 9, ink);
        fill(l, cx - 1, cy + 9, cx + 1, cy + 13, ink);
        fill(l, cx - 13, cy - 1, cx - 9, cy + 1, ink);
        fill(l, cx + 9, cy - 1, cx + 13, cy + 1, ink);
        break;
    }
    default: {
        int x1 = a.x1 + d;
        if (b->led) {
            lv_area_t la = { a.x1 + 12 + d, cy - 6, a.x1 + 23 + d, cy + 5 };
            bevel(l, &la, b->on ? 0x20FF30 : 0x1C4A20, C_BTN_LO, C_BTN_HI, 1);
            x1 += 22;
        }
        text(l, &font_text, b->text, x1, a.y1 + d, a.x2 + d, a.y2 + d, ink, LV_TEXT_ALIGN_CENTER);
    }
    }
}

static void press_redraw(lv_event_t *e)
{
    lv_obj_invalidate(lv_event_get_target(e));
}

static void button_free(lv_event_t *e)
{
    lv_free(lv_obj_get_user_data(lv_event_get_target(e)));
}

static lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h, icon_t icon, const char *s, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *o = plain(parent, x, y, w, h);
    btn_t *b = lv_malloc_zeroed(sizeof(*b));
    b->icon = icon;
    b->text = s;
    lv_obj_set_user_data(o, b);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(o, 4);
    lv_obj_add_event_cb(o, button_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, button_free, LV_EVENT_DELETE, NULL);
    /* plain objects have no pressed style, so ask for the redraw */
    lv_obj_add_event_cb(o, press_redraw, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(o, press_redraw, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(o, press_redraw, LV_EVENT_PRESS_LOST, NULL);
    if (cb) {
        lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, ud);
    }
    return o;
}

static void button_lamp(lv_obj_t *o, bool on)
{
    btn_t *b = lv_obj_get_user_data(o);
    if (!b->led || b->on != on) {
        b->led = true;
        b->on = on;
        lv_obj_invalidate(o);
    }
}

static void button_text(lv_obj_t *o, const char *s)
{
    btn_t *b = lv_obj_get_user_data(o);
    if (b->text != s) {
        b->text = s;
        lv_obj_invalidate(o);
    }
}

static void message(const char *s)
{
    lv_label_set_text(o_title, s);
    s_msg_until = plat_ms() + 1500;
}

/* --------------------------------------------------------------- sliders */
typedef enum { S_SEEK, S_VOL, S_BAL, S_BAND } slider_t;

static uint32_t heat(int v, int max)    /* green - yellow - red, as Winamp's sliders */
{
    int t = v < 0 ? 0 : v > max ? max : v;
    int r = t * 2 < max ? 40 + 200 * t * 2 / max : 240;
    int g = t * 2 < max ? 190 : 190 - 150 * (t * 2 - max) / max;
    return r << 16 | g << 8 | 0x18;
}

static void slider_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *l = lv_event_get_layer(e);
    slider_t kind = (slider_t)(uintptr_t)lv_event_get_user_data(e);
    int v = lv_slider_get_value(o), lo = lv_slider_get_min_value(o), hi = lv_slider_get_max_value(o);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2;
    lv_area_t g, k;
    if (kind == S_BAND) {
        const int kh = 26;
        g = (lv_area_t){ cx - 8, a.y1, cx + 8, a.y2 };
        bevel(l, &g, heat(v - lo, hi - lo), C_DARK, C_LIGHT, 2);
        int y = a.y2 - kh + 1 - (lv_area_get_height(&a) - kh) * (v - lo) / (hi - lo);
        k = (lv_area_t){ cx - 19, y, cx + 19, y + kh - 1 };
        bevel(l, &k, C_BTN, C_BTN_HI, C_BTN_LO, 3);
        fill(l, k.x1 + 5, y + kh / 2 - 1, k.x2 - 5, y + kh / 2, C_INK);
        return;
    }
    int kw = kind == S_SEEK ? 64 : 36, gh = kind == S_SEEK ? 12 : 9;
    int x = a.x1 + (lv_area_get_width(&a) - kw) * (v - lo) / (hi > lo ? hi - lo : 1);
    g = (lv_area_t){ a.x1, cy - gh, a.x2, cy + gh };
    uint32_t c = kind == S_SEEK ? 0x1A1A2A : kind == S_VOL ? heat(v, 100) : heat(abs(v), 100);
    bevel(l, &g, c, C_DARK, C_LIGHT, 2);
    if (kind == S_SEEK && s_st.state == PS_STOPPED) {
        return;
    }
    k = (lv_area_t){ x, a.y1 + 2, x + kw - 1, a.y2 - 2 };
    if (kind == S_SEEK) {
        bevel(l, &k, C_GOLD, 0xFFF0B8, 0x6E5C28, 3);
        for (int i = -8; i <= 8; i += 8) {
            fill(l, x + kw / 2 + i - 1, k.y1 + 9, x + kw / 2 + i, k.y2 - 9, 0x6E5C28);
        }
    } else {
        bevel(l, &k, C_BTN, C_BTN_HI, C_BTN_LO, 3);
        fill(l, x + kw / 2 - 1, k.y1 + 8, x + kw / 2, k.y2 - 8, C_INK);
    }
}

static lv_obj_t *slider(lv_obj_t *parent, int x, int y, int w, int h, slider_t kind, int lo, int hi, int v, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *o = lv_slider_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_slider_set_range(o, lo, hi);
    lv_slider_set_value(o, v, LV_ANIM_OFF);
    if (kind == S_BAND) {
        lv_slider_set_orientation(o, LV_SLIDER_ORIENTATION_VERTICAL);
    }
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_set_ext_click_area(o, 6);
    lv_obj_add_event_cb(o, slider_draw, LV_EVENT_DRAW_MAIN, (void *)(uintptr_t)kind);
    lv_obj_add_event_cb(o, cb, LV_EVENT_VALUE_CHANGED, ud);
    lv_obj_add_event_cb(o, press_redraw, LV_EVENT_VALUE_CHANGED, NULL);
    return o;
}

/* --------------------------------------------------------- main: display */
/* seven-segment digit; bits a..g */
static void digit(lv_layer_t *l, int x, int y, int w, int h, int v)
{
    static const uint8_t seg[] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F, 0x40, 0x00 };
    const int t = 7, m = h / 2;
    uint8_t s = seg[v];
#define SEG(bit, x1, y1, x2, y2) fill(l, x + (x1), y + (y1), x + (x2), y + (y2), (s >> bit) & 1 ? C_LED : C_LED_OFF)
    SEG(0, 3, 0, w - 4, t - 1);
    SEG(1, w - t, 3, w - 1, m - 2);
    SEG(2, w - t, m + 2, w - 1, h - 4);
    SEG(3, 3, h - t, w - 4, h - 1);
    SEG(4, 0, m + 2, t - 1, h - 4);
    SEG(5, 0, 3, t - 1, m - 2);
    SEG(6, 3, m - t / 2, w - 4, m + t / 2);
#undef SEG
}

static int s_shown_s = -1;
static bool s_blink_off;

static void time_draw(lv_event_t *e)
{
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target(e), &a);
    int x = a.x1, y = a.y1;
    /* play state */
    if (s_st.state == PS_PLAYING) {
        triangle(l, x, y + 12, x, y + 40, x + 22, y + 26, C_LED);
    } else if (s_st.state == PS_PAUSED) {
        fill(l, x, y + 13, x + 7, y + 39, C_LED);
        fill(l, x + 14, y + 13, x + 21, y + 39, C_LED);
    } else {
        fill(l, x, y + 16, x + 20, y + 36, C_LED);
    }
    int s = s_shown_s, d[4] = { 11, 11, 11, 11 };
    if (s >= 0 && !s_blink_off) {
        int mm = s / 60;                /* past 99:59 it shows hours:minutes */
        int hi = mm < 100 ? mm : mm / 60, lo = mm < 100 ? s % 60 : mm % 60;
        d[0] = hi / 10 % 10; d[1] = hi % 10; d[2] = lo / 10; d[3] = lo % 10;
    }
    if (s_remaining && s >= 0) {
        fill(l, x + 34, y + 23, x + 48, y + 28, C_LED);
    }
    static const int dx[4] = { 56, 104, 170, 218 };
    for (int i = 0; i < 4; i++) {
        digit(l, x + dx[i], y, 40, 62, d[i]);
    }
    uint32_t c = d[0] == 11 ? C_LED_OFF : C_LED;
    fill(l, x + 153, y + 16, x + 159, y + 22, c);
    fill(l, x + 153, y + 40, x + 159, y + 46, c);
}

/* visualizer: written straight into an RGB565 image */
static uint16_t *s_vis;
static lv_draw_buf_t s_vis_db, s_graph_db;
static uint16_t *s_graph;

static uint16_t rgb565(uint32_t c)
{
    return (c >> 8 & 0xF800) | (c >> 5 & 0x07E0) | (c >> 3 & 0x001F);
}

static void put_rect(uint16_t *fb, int stride, int x, int y, int w, int h, uint16_t c)
{
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            fb[(y + j) * stride + x + i] = c;
        }
    }
}

static void vis_update(void)
{
    static float level[VIS_BARS], peak[VIS_BARS], hold[VIS_BARS], in[SPEC_N];
    static bool idle;
    bool playing = s_st.state == PS_PLAYING;
    if (!playing && idle) {
        return;
    }
    memset(s_vis, 0, VIS_W * VIS_H * 2);
    dsp_tap_read(in, audio_out_latency());
    if (!playing) {
        memset(in, 0, sizeof(in));
    }
    bool busy = false;
    if (s_set.scope) {
        int at = 0;             /* start at a rising zero crossing: a steadier trace */
        while (at < SPEC_N - 2 * VIS_W && !(in[at] < 0 && in[at + 1] >= 0)) {
            at++;
        }
        int last = VIS_H / 2;
        for (int x = 0; x < VIS_W; x++) {
            int y = VIS_H / 2 - (int)(in[at + 2 * x < SPEC_N ? at + 2 * x : SPEC_N - 1] * VIS_H * 0.7f);
            y = y < 1 ? 1 : y > VIS_H - 3 ? VIS_H - 3 : y;
            int y0 = x && last < y ? last : y, y1 = x && last > y ? last : y;
            put_rect(s_vis, VIS_W, x, y0, 1, y1 - y0 + 2, rgb565(C_LED));
            last = y;
        }
    } else {
        float bars[VIS_BARS] = {0};
        if (playing) {
            dsp_spectrum(in, s_st.info.rate, bars, VIS_BARS);
        }
        const int step = 5, rows = VIS_H / step, bw = VIS_W / VIS_BARS;
        for (int b = 0; b < VIS_BARS; b++) {
            level[b] = bars[b] > level[b] ? bars[b] : level[b] - 0.055f;
            level[b] = level[b] < 0 ? 0 : level[b];
            if (level[b] >= peak[b]) {
                peak[b] = level[b];
                hold[b] = 12;
            } else if (hold[b] > 0) {
                hold[b]--;
            } else {
                peak[b] -= 0.025f;
            }
            int n = (int)(level[b] * rows + 0.5f), p = (int)(peak[b] * rows + 0.5f);
            for (int r = 0; r < n; r++) {
                put_rect(s_vis, VIS_W, b * bw + 1, VIS_H - (r + 1) * step, bw - 2, step - 1, rgb565(heat(r, rows - 1)));
            }
            if (p > 0) {
                put_rect(s_vis, VIS_W, b * bw + 1, VIS_H - p * step, bw - 2, 2, rgb565(0xB8C0D0));
                busy = true;
            }
        }
    }
    idle = !playing && !busy;
    lv_obj_invalidate(o_vis);
}

static void graph_update(void)
{
    memset(s_graph, 0, GRAPH_W * GRAPH_H * 2);
    put_rect(s_graph, GRAPH_W, 0, GRAPH_H / 2, GRAPH_W, 1, rgb565(0x303848));
    int last = -1;
    for (int x = 0; x < GRAPH_W; x++) {
        float db = dsp_curve_db(&s_set.eq, 40.0f * powf(18000.0f / 40.0f, (float)x / (GRAPH_W - 1)));
        int y = GRAPH_H / 2 - (int)lroundf(db * (GRAPH_H / 2 - 2) / 15.0f);
        y = y < 0 ? 0 : y > GRAPH_H - 2 ? GRAPH_H - 2 : y;
        int y0 = last >= 0 && last < y ? last : y, y1 = last > y ? last : y;
        for (int j = y0; j <= y1 + 1; j++) {
            s_graph[j * GRAPH_W + x] = rgb565(s_set.eq.on ? heat(GRAPH_H - j, GRAPH_H) : 0x606878);
        }
        last = y;
    }
    lv_obj_invalidate(o_graph);
}

static lv_obj_t *pixels(lv_obj_t *parent, int x, int y, int w, int h, uint16_t **px, lv_draw_buf_t *db)
{
    uint32_t stride = w * 2;
    *px = lv_malloc_zeroed(stride * h + LV_DRAW_BUF_ALIGN);
    uint8_t *al = (uint8_t *)(((uintptr_t)*px + LV_DRAW_BUF_ALIGN - 1) & ~(uintptr_t)(LV_DRAW_BUF_ALIGN - 1));
    *px = (uint16_t *)al;
    lv_draw_buf_init(db, w, h, LV_COLOR_FORMAT_RGB565, stride, al, stride * h);
    lv_obj_t *o = lv_image_create(parent);
    lv_image_set_src(o, db);
    lv_obj_set_pos(o, x, y);
    return o;
}

/* ------------------------------------------------------------- callbacks */
static void on_transport(lv_event_t *e)
{
    switch ((icon_t)(uintptr_t)lv_event_get_user_data(e)) {
    case I_PREV:  player_prev(); break;
    case I_PLAY:  player_play(); break;
    case I_PAUSE: player_pause(); break;
    case I_STOP:  player_stop(); break;
    case I_NEXT:  player_next(); break;
    default: break;
    }
}

static void modes_apply(void)
{
    static const char *const rep[] = { "REPEAT", "REPEAT", "REP 1" };
    button_lamp(o_shuf, s_set.shuffle);
    button_lamp(o_rep, s_set.repeat != REPEAT_OFF);
    button_text(o_rep, rep[s_set.repeat]);
    player_set_mode(s_set.shuffle, s_set.repeat);
}

static void on_shuffle(lv_event_t *e)
{
    s_set.shuffle = !s_set.shuffle;
    modes_apply();
    set_dirty();
}

static void on_repeat(lv_event_t *e)
{
    s_set.repeat = (s_set.repeat + 1) % 3;
    modes_apply();
    set_dirty();
}

static bool s_seeking;

static void on_seek(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    int64_t dur = s_st.info.duration_ms;
    int ms = (int)(dur * lv_slider_get_value(o_seek) / 1000);
    if (s_st.state == PS_STOPPED) {
        return;
    }
    if (c == LV_EVENT_VALUE_CHANGED) {
        char t[64];
        s_seeking = true;
        snprintf(t, sizeof(t), "SEEK TO: %d:%02d / %d:%02d", ms / 60000, ms / 1000 % 60, (int)(dur / 60000), (int)(dur / 1000 % 60));
        message(t);
    } else if (s_seeking) {
        s_seeking = false;
        if (c == LV_EVENT_RELEASED) {
            player_seek(ms);
            s_st.pos_ms = ms;
        }
    }
}

#define DOUBLE_MS 400       /* two presses of its play/pause key this close: next track */
#define VOLUME_STEP 5       /* % for a press of a headset's key */

static void on_volume(lv_event_t *e)
{
    char t[32];
    s_set.volume = lv_slider_get_value(o_vol);
    audio_out_volume(s_set.volume);
    snprintf(t, sizeof(t), "VOLUME: %d%%", s_set.volume);
    message(t);
    set_dirty();
}

/* the buttons of a USB headset */
static void headset_keys(void)
{
    int steps = plat_volume_keys();
    if (steps) {
        lv_slider_set_value(o_vol, s_set.volume + steps * VOLUME_STEP, LV_ANIM_OFF);    /* it clamps */
        on_volume(NULL);
    }
    /* the first press acts at once, so pausing does not lag; a second one
       soon after skips, which also starts playing again */
    static uint32_t pressed_at;
    static bool pressed;
    uint32_t now = plat_ms();
    for (int n = plat_play_key(); n > 0; n--) {
        if (pressed && now - pressed_at < DOUBLE_MS) {
            pressed = false;
            player_next();
        } else {
            pressed = true;
            pressed_at = now;
            if (s_st.state == PS_STOPPED) {
                player_play();
            } else {
                player_pause();
            }
        }
    }
    int track = plat_track_keys();
    if (track > 0) {
        player_next();
    } else if (track < 0) {
        player_prev();
    }
}

static void on_balance(lv_event_t *e)
{
    char t[32];
    int v = lv_slider_get_value(o_bal);
    if (abs(v) < 12) {          /* catches at the centre */
        v = 0;
        lv_slider_set_value(o_bal, 0, LV_ANIM_OFF);
    }
    s_set.eq.balance = v;
    dsp_set(&s_set.eq);
    if (v) {
        snprintf(t, sizeof(t), "BALANCE: %d%% %s", abs(v), v < 0 ? "LEFT" : "RIGHT");
    } else {
        snprintf(t, sizeof(t), "BALANCE: CENTER");
    }
    message(t);
    set_dirty();
}

static void on_time(lv_event_t *e)
{
    s_remaining = !s_remaining;
    lv_obj_invalidate(o_time);
}

static void on_vis(lv_event_t *e)
{
    s_set.scope = !s_set.scope;
    set_dirty();
}

static void on_brightness(lv_event_t *e)
{
    static const int8_t steps[] = { 1, 2, 3, 5, 10, 25, 45, 70, 100 };    /* below 10 for a dark room */
    const int n = sizeof(steps) / sizeof(steps[0]);
    int i = 0;
    while (i < n && steps[i] <= s_set.brightness) {
        i++;
    }
    s_set.brightness = steps[i % n];
    plat_brightness(s_set.brightness);
    char t[32];
    snprintf(t, sizeof(t), "BRIGHTNESS: %d%%", s_set.brightness);
    message(t);
    set_dirty();
}

/* ------------------------------------------------------------- pop-up menu */
static void menu_close(void)
{
    if (o_menu) {
        lv_obj_delete_async(o_menu);
        o_menu = NULL;
    }
}

/* the menu takes every touch on the screen; one outside its frame closes it */
static void on_menu_away(lv_event_t *e)
{
    lv_point_t p;
    lv_area_t a;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_obj_get_coords(lv_event_get_target(e), &a);
    if (p.x < a.x1 || p.x > a.x2 || p.y < a.y1 || p.y > a.y2) {
        menu_close();
    }
}

static void menu_frame_draw(lv_event_t *e)
{
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target(e), &a);
    bevel(lv_event_get_layer(e), &a, C_BODY, C_LIGHT, C_DARK, 3);
}

typedef struct { const char *text; lv_event_cb_t cb; void *ud; } item_t;

static void menu_open(const char *title, const item_t *it, int n)
{
    menu_close();
    int h = 84 + n * 84, w = 480;
    /* only as large as it looks: opening and closing redraw just this area */
    lv_obj_t *f = o_menu = plain(lv_layer_top(), (UI_W - w) / 2, (UI_H - h) / 2, w, h);
    lv_obj_add_flag(f, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(f, UI_H);
    lv_obj_add_event_cb(f, on_menu_away, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(f, menu_frame_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_t *t = label(f, &font_text, C_WHITE, 20, 24, title);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(t, w - 40, lv_font_get_line_height(&font_text));
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    for (int i = 0; i < n; i++) {
        button(f, 24, 72 + i * 84, w - 48, 72, I_TEXT, it[i].text, it[i].cb, it[i].ud);
    }
}

static void on_cancel(lv_event_t *e) { menu_close(); }

static void power_off(void)
{
    plat_settings_save(&s_set, sizeof(s_set));
    player_stop();
    plat_sleep_ms(200);
    plat_power_off();
}

static void on_power_yes(lv_event_t *e)
{
    power_off();
    menu_close();
}

static void on_power(lv_event_t *e)
{
    const item_t it[] = { { "POWER OFF", on_power_yes, NULL }, { "CANCEL", on_cancel, NULL } };
    menu_open("Switch the player off?", it, 2);
}

/* ------------------------------------------------------------- equalizer */
static void eq_apply(void)
{
    dsp_set(&s_set.eq);
    button_lamp(o_eq_led, s_set.eq.on);
    graph_update();
    set_dirty();
}

static void on_eq_on(lv_event_t *e)
{
    s_set.eq.on = !s_set.eq.on;
    eq_apply();
}

static void on_band(lv_event_t *e)
{
    int i = (int)(uintptr_t)lv_event_get_user_data(e), v = lv_slider_get_value(lv_event_get_target(e));
    char t[48];
    if (i == 0) {
        s_set.eq.preamp = v;
        snprintf(t, sizeof(t), "EQ: PREAMP: %+d DB", v);
    } else {
        int f = eq_freq[i - 1];
        s_set.eq.band[i - 1] = v;
        snprintf(t, sizeof(t), f < 1000 ? "EQ: %dHZ: %+d DB" : "EQ: %dKHZ: %+d DB", f < 1000 ? f : f / 1000, v);
    }
    message(t);
    eq_apply();
}

static const struct { const char *name; int8_t pre, band[EQ_BANDS]; } presets[] = {
    { "FLAT",       0, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
    { "ROCK",      -4, { 6, 4, -3, -5, -2, 3, 6, 7, 7, 7 } },
    { "POP",       -3, { -1, 3, 5, 5, 3, -1, -2, -2, -1, -1 } },
    { "DANCE",     -5, { 7, 5, 2, 0, 0, -4, -5, -5, 0, 0 } },
    { "CLASSICAL",  0, { 0, 0, 0, 0, 0, 0, -5, -5, -5, -7 } },
    { "FULL BASS", -6, { 8, 8, 8, 4, 1, -3, -6, -7, -8, -8 } },
    { "TAB5 SPEAKER", -4, { -8, 3, 5, 2, 0, 1, 2, 3, 3, 2 } },
};
#define NPRESETS (int)(sizeof(presets) / sizeof(presets[0]))

static void on_preset_pick(lv_event_t *e)
{
    int k = (int)(uintptr_t)lv_event_get_user_data(e);
    menu_close();
    s_set.eq.on = true;
    s_set.eq.preamp = presets[k].pre;
    memcpy(s_set.eq.band, presets[k].band, sizeof(s_set.eq.band));
    lv_slider_set_value(o_band[0], s_set.eq.preamp, LV_ANIM_OFF);
    for (int i = 0; i < EQ_BANDS; i++) {
        lv_slider_set_value(o_band[i + 1], s_set.eq.band[i], LV_ANIM_OFF);
    }
    lv_obj_invalidate(o_eq);
    eq_apply();
}

static void on_presets(lv_event_t *e)
{
    item_t it[NPRESETS];
    for (int i = 0; i < NPRESETS; i++) {
        it[i] = (item_t){ presets[i].name, on_preset_pick, (void *)(uintptr_t)i };
    }
    menu_open("Equalizer preset", it, NPRESETS);
}

/* ------------------------------------------------------------------- DFX */
static const char *const fx_names[DFX_COUNT] = { "FIDELITY", "AMBIENCE", "3D SURROUND", "DYN. BOOST", "HYPERBASS" };

static void dfx_apply(void)
{
    dsp_set_dfx(&s_set.dfx);
    button_lamp(o_dfx_led, s_set.dfx.on);
    set_dirty();
}

static void on_dfx_on(lv_event_t *e)
{
    s_set.dfx.on = !s_set.dfx.on;
    message(s_set.dfx.on ? "DFX: ON" : "DFX: OFF");
    dfx_apply();
}

static void on_fx(lv_event_t *e)
{
    int i = (int)(uintptr_t)lv_event_get_user_data(e);
    char t[48];
    s_set.dfx.amount[i] = lv_slider_get_value(o_fx[i]);
    snprintf(t, sizeof(t), "DFX: %s: %d", fx_names[i], s_set.dfx.amount[i]);
    message(t);
    dfx_apply();
}

static const struct { const char *name; int8_t amount[DFX_COUNT]; } fx_presets[] = {
    { "DEFAULT",      { 5, 2, 4, 5, 5 } },
    { "HEADPHONES",   { 4, 4, 5, 3, 4 } },
    { "TAB5 SPEAKER", { 4, 1, 6, 8, 8 } },
    { "LIVE",         { 5, 7, 7, 4, 4 } },
    { "SPEECH",       { 6, 0, 0, 8, 0 } },
    { "PARTY",        { 6, 3, 6, 9, 9 } },
};
#define NFXPRESETS (int)(sizeof(fx_presets) / sizeof(fx_presets[0]))

static void on_fx_preset_pick(lv_event_t *e)
{
    int k = (int)(uintptr_t)lv_event_get_user_data(e);
    menu_close();
    s_set.dfx.on = true;
    memcpy(s_set.dfx.amount, fx_presets[k].amount, sizeof(s_set.dfx.amount));
    for (int i = 0; i < DFX_COUNT; i++) {
        lv_slider_set_value(o_fx[i], s_set.dfx.amount[i], LV_ANIM_OFF);
    }
    lv_obj_invalidate(o_dfx);
    dfx_apply();
}

static void on_fx_presets(lv_event_t *e)
{
    item_t it[NFXPRESETS];
    for (int i = 0; i < NFXPRESETS; i++) {
        it[i] = (item_t){ fx_presets[i].name, on_fx_preset_pick, (void *)(uintptr_t)i };
    }
    menu_open("DFX preset", it, NFXPRESETS);
}

/* ------------------------------------------------- playlist and browser */
static int s_menu_row;

static int row_count(void) { return s_browse ? s_nfiles : pl_count(); }

static void rows_resize(void)
{
    int h = row_count() * ROW_H;
    lv_obj_set_height(o_rows, h > 0 ? h : 1);
    lv_obj_invalidate(o_scroll);
}

static void show_current(void)
{
    int i = pl_current();
    if (s_browse || i < 0) {
        return;
    }
    lv_obj_update_layout(o_scroll);
    int y = i * ROW_H, top = lv_obj_get_scroll_y(o_scroll), h = lv_obj_get_height(o_scroll);
    if (y < top || y + ROW_H > top + h) {
        lv_obj_scroll_to_y(o_scroll, y - h / 2 + ROW_H / 2, LV_ANIM_OFF);
    }
}

static void list_draw(lv_event_t *e)
{
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o_rows, &a);
    const lv_area_t *clip = &l->_clip_area;
    int n = row_count(), first = (clip->y1 - a.y1) / ROW_H, last = (clip->y2 - a.y1) / ROW_H;
    int cur = pl_current();
    first = first < 0 ? 0 : first;
    for (int i = first; i <= last && i < n; i++) {
        int y = a.y1 + i * ROW_H;
        char s[300], t[260], d[24] = "";
        uint32_t c = C_LED;
        if (s_browse) {
            snprintf(s, sizeof(s), "%s%s", s_files[i].dir ? "[ " : "", s_files[i].name);
            if (s_files[i].dir) {
                strcat(s, " ]");
                c = C_GOLD;
            }
        } else {
            int ms = 0;
            meta_t meta = META_NONE;
            if (!pl_row(i, t, sizeof(t), &ms, &meta)) {
                break;
            }
            snprintf(s, sizeof(s), "%d. %s", i + 1, t);
            if (meta == META_BAD) {
                c = 0x907070;
                strcpy(d, "--:--");
            } else if (ms > 0) {
                snprintf(d, sizeof(d), "%d:%02d", ms / 60000, ms / 1000 % 60);
            }
            if (i == cur) {
                fill(l, a.x1, y, a.x2, y + ROW_H - 1, C_SEL);
                c = C_WHITE;
            }
        }
        /* the title is cut short of the time */
        lv_area_t keep = l->_clip_area, cut = { a.x1, y, a.x2 - (d[0] ? 96 : 12), y + ROW_H - 1 };
        cut.x1 = LV_MAX(cut.x1, keep.x1);
        cut.y1 = LV_MAX(cut.y1, keep.y1);
        cut.x2 = LV_MIN(cut.x2, keep.x2);
        cut.y2 = LV_MIN(cut.y2, keep.y2);
        if (cut.x1 <= cut.x2 && cut.y1 <= cut.y2) {
            l->_clip_area = cut;
            text(l, &font_text, s, a.x1 + 12, y, a.x2, y + ROW_H - 1, c, LV_TEXT_ALIGN_LEFT);
        }
        l->_clip_area = keep;
        if (d[0]) {
            text(l, &font_text, d, a.x1, y, a.x2 - 12, y + ROW_H - 1, c, LV_TEXT_ALIGN_RIGHT);
        }
    }
}

static void browse_free(void)
{
    for (int i = 0; i < s_nfiles; i++) {
        free(s_files[i].name);
    }
    free(s_files);
    s_files = NULL;
    s_nfiles = 0;
}

static int by_kind_name(const void *a, const void *b)
{
    const file_t *x = a, *y = b;
    return x->dir != y->dir ? y->dir - x->dir : strcasecmp(x->name, y->name);
}

static void browse_to(const char *dir)
{
    text_copy(s_dir, sizeof(s_dir), dir);
    browse_free();
    DIR *d = opendir(s_dir);
    int cap = 0;
    struct dirent *e;
    while (d && (e = readdir(d))) {
        bool is_dir = e->d_type == DT_DIR;
        if (e->d_name[0] == '.' || strncasecmp(e->d_name, "tabamp.m3u8", 11) == 0 || (!is_dir && !text_is_audio(e->d_name) && !text_has_ext(e->d_name, "m3u") && !text_has_ext(e->d_name, "m3u8"))) {
            continue;
        }
        if (s_nfiles == cap) {
            cap = cap ? cap * 2 : 64;
            file_t *f = realloc(s_files, cap * sizeof(file_t));
            if (!f) {
                break;
            }
            s_files = f;
        }
        char *name = strdup(e->d_name);
        if (name) {
            s_files[s_nfiles++] = (file_t){ name, is_dir };
        }
    }
    if (d) {
        closedir(d);
    }
    if (s_nfiles) {
        qsort(s_files, s_nfiles, sizeof(file_t), by_kind_name);
    }
    rows_resize();
    lv_obj_scroll_to_y(o_scroll, 0, LV_ANIM_OFF);
}

static void pane_update(void)
{
    button_lamp(o_filesbtn, s_browse);
    lv_obj_invalidate(o_pl);
    button_text(o_b1, s_browse ? "UP" : "CLEAR");
    button_text(o_b2, s_browse ? "ADD ALL" : "CURRENT");
    button_text(o_b3, s_browse ? "DONE" : "FILES");
    rows_resize();
}

static void browse_set(bool on)
{
    if (on && !s_root) {
        message("NO SD CARD");
        return;
    }
    s_browse = on;
    if (on) {
        browse_to(s_dir[0] ? s_dir : s_root);
    } else {
        browse_free();
    }
    pane_update();
    show_current();
}

static void on_files(lv_event_t *e) { browse_set(!s_browse); }

static void on_clear_yes(lv_event_t *e)
{
    player_stop();
    pl_clear();
    menu_close();
}

static void on_b1(lv_event_t *e)
{
    if (!s_browse) {
        const item_t it[] = { { "CLEAR PLAYLIST", on_clear_yes, NULL }, { "CANCEL", on_cancel, NULL } };
        menu_open("Files on the card are kept", it, 2);
        return;
    }
    char *s = strrchr(s_dir, '/');
    if (strcmp(s_dir, s_root) != 0 && s && s != s_dir) {
        char up[512];
        snprintf(up, sizeof(up), "%.*s", (int)(s - s_dir), s_dir);
        browse_to(up);
    }
}

static void on_b2(lv_event_t *e)
{
    if (s_browse) {
        player_add(s_dir, false);
        message("ADDING FOLDER...");
    } else {
        show_current();
    }
}

static void on_remove(lv_event_t *e)
{
    pl_remove(s_menu_row);
    menu_close();
}

static void on_row_play(lv_event_t *e)
{
    player_play_index(s_menu_row);
    menu_close();
}

static int touched_row(void)
{
    lv_point_t p;
    lv_area_t a;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_obj_get_coords(o_rows, &a);
    int i = (p.y - a.y1) / ROW_H;
    return p.y >= a.y1 && i < row_count() ? i : -1;
}

static bool s_long;     /* this touch already opened the menu */

static void on_row(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) {
        s_long = false;
        return;
    }
    int i = touched_row();
    if (i < 0) {
        return;
    }
    if (c == LV_EVENT_LONG_PRESSED && !s_browse) {
        const item_t it[] = { { "PLAY", on_row_play, NULL }, { "REMOVE FROM LIST", on_remove, NULL }, { "CANCEL", on_cancel, NULL } };
        char t[256];
        int ms;
        meta_t m;
        s_long = true;
        s_menu_row = i;
        if (pl_row(i, t, sizeof(t), &ms, &m)) {
            menu_open(t, it, 3);
        }
    } else if (c == LV_EVENT_SHORT_CLICKED && !s_long) {
        if (!s_browse) {
            player_play_index(i);
            return;
        }
        char path[800];
        snprintf(path, sizeof(path), "%s/%s", s_dir, s_files[i].name);
        if (strlen(path) >= sizeof(s_dir)) {
            message("PATH TOO LONG");
        } else if (s_files[i].dir) {
            browse_to(path);
        } else {
            player_add(path, true);
            message("ADDED");
        }
    }
}

static void show(lv_obj_t *o, bool on)
{
    if (on) {
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

static void layout(void)
{
    int y = MAIN_H + (s_set.panel != PANEL_NONE ? EQ_H : 0);
    show(o_eq, s_set.panel == PANEL_EQ);
    show(o_dfx, s_set.panel == PANEL_DFX);
    int h = UI_H - y, list = h - TITLE_H - PL_BAR_H;
    lv_obj_set_pos(o_pl, 0, y);
    lv_obj_set_size(o_pl, UI_W, h);
    lv_obj_set_size(lv_obj_get_parent(o_scroll), UI_W - 24, list);
    lv_obj_set_size(o_scroll, UI_W - 28, list - 4);
    int by = h - PL_BAR_H + 10;
    lv_obj_set_y(o_b1, by);
    lv_obj_set_y(o_b2, by);
    lv_obj_set_y(o_b3, by);
    lv_obj_set_y(lv_obj_get_parent(o_pl_info), by + 6);
    button_lamp(o_eqbtn, s_set.panel == PANEL_EQ);
    button_lamp(o_dfxbtn, s_set.panel == PANEL_DFX);
    show_current();
}

/* EQ and DFX share a place; the button of the one showing hides it */
static void on_panel(lv_event_t *e)
{
    panel_t p = (panel_t)(uintptr_t)lv_event_get_user_data(e);
    s_set.panel = s_set.panel == p ? PANEL_NONE : p;
    layout();
    set_dirty();
}

/* ---------------------------------------------------------- once a frame */
#ifndef BLANK_MS
#define BLANK_MS 60000
#endif
#ifndef IDLE_OFF_MS
#define IDLE_OFF_MS (5 * 60000)     /* dark, silent and unplugged this long: switch off */
#endif
static uint32_t s_touch_at;
static bool s_blank, s_swallow;
static volatile bool s_dark_now;

void ui_dark_now(void) { s_dark_now = true; }

bool ui_touch_activity(bool down)
{
    if (down) {
        s_touch_at = plat_ms();
        if (s_blank) {
            s_blank = false;
            s_swallow = true;
            plat_brightness(s_set.brightness);
        }
    } else {
        s_swallow = false;
    }
    return !s_swallow;
}

static void frame(lv_timer_t *t)
{
    static uint32_t pl_ver = ~0u, list_ver = ~0u, slow_at;
    static int cur = -2;
    static unsigned errors;
    static play_state_t state = PS_STOPPED;
    static bool first = true, scanning, unplugged;
    static uint32_t busy_at;
    uint32_t now = plat_ms();
    player_status(&s_st);
    headset_keys();

    bool dark_now = s_dark_now;
    s_dark_now = false;
    if (!s_blank && (dark_now || now - s_touch_at > BLANK_MS)) {
        s_blank = true;
        plat_brightness(0);
    }
    if (!s_blank || !unplugged || s_st.state == PS_PLAYING || s_st.scanning) {
        busy_at = now;
    } else if (now - busy_at > IDLE_OFF_MS) {
        busy_at = now;
        power_off();
    }
    if (s_set_dirty && now - s_set_at > 2000) {
        s_set_dirty = false;
        plat_settings_save(&s_set, sizeof(s_set));
    }
    if (first || now - slow_at > 5000) {
        bool charging = false;
        int pct = plat_battery(&charging);
        unplugged = plat_on_battery();
        char s[24] = "";
        if (pct >= 0) {
            snprintf(s, sizeof(s), "%s%d%%", charging ? "+" : "", pct);
        }
        set_text(o_batt, s);
        slow_at = now;
    }
    if (s_blank) {
        return;                 /* nothing to see: leave the CPU to the music */
    }

    if (first || s_st.state != state) {
        state = s_st.state;
        lv_obj_invalidate(o_time);
        lv_obj_invalidate(o_seek);
    }
    /* time */
    int ms = s_st.pos_ms, sec;
    if (s_remaining && s_st.info.duration_ms > 0) {
        ms = s_st.info.duration_ms - ms;
    }
    sec = s_st.state == PS_STOPPED ? -1 : ms < 0 ? 0 : ms / 1000;
    bool blink = s_st.state == PS_PAUSED && now % 1000 > 500;
    if (sec != s_shown_s || blink != s_blink_off) {
        s_shown_s = sec;
        s_blink_off = blink;
        lv_obj_invalidate(o_time);
    }
    /* position */
    if (!s_seeking) {
        int v = s_st.state != PS_STOPPED && s_st.info.duration_ms > 0 ? (int)((int64_t)s_st.pos_ms * 1000 / s_st.info.duration_ms) : 0;
        if (v != lv_slider_get_value(o_seek)) {
            lv_slider_set_value(o_seek, v, LV_ANIM_OFF);
            lv_obj_invalidate(o_seek);
        }
    }
    /* stream */
    char s[300];
    bool open = s_st.state != PS_STOPPED;
    snprintf(s, sizeof(s), open ? "%d" : "", s_st.kbps);
    set_text(o_kbps, s);
    snprintf(s, sizeof(s), open ? "%d" : "", s_st.info.rate / 1000);
    set_text(o_khz, s);
    snprintf(s, sizeof(s), open ? "%s %s" : "", s_st.info.codec, s_st.info.channels == 1 ? "MONO" : "STEREO");
    set_text(o_stereo, s);
    set_text(o_usb, audio_out_usb() ? "USB" : "");
    /* title */
    if (s_st.errors != errors) {
        errors = s_st.errors;
        message("CANNOT PLAY THIS FILE");
    }
    if ((int32_t)(now - s_msg_until) >= 0) {
        if (open) {
            int d = s_st.info.duration_ms / 1000;
            snprintf(s, sizeof(s), "%d. %s (%d:%02d)", pl_current() + 1, s_st.title, d / 60, d % 60);
        } else if (!s_root) {
            snprintf(s, sizeof(s), "NO SD CARD");
        } else if (pl_count() == 0) {
            snprintf(s, sizeof(s), s_st.scanning ? "READING THE CARD..." : "NO MUSIC - PUT MP3 OR OPUS FILES IN /Music");
        } else {
            snprintf(s, sizeof(s), "TABAMP - %d TRACKS", pl_count());
        }
        set_text(o_title, s);
    }
    vis_update();
    /* list */
    if (pl_version() != pl_ver || s_st.scanning != scanning) {
        pl_ver = pl_version();
        scanning = s_st.scanning;
        if (pl_list_version() != list_ver) {
            list_ver = pl_list_version();
            rows_resize();
        } else {
            lv_obj_invalidate(o_scroll);
        }
        int m = (int)(pl_total_ms() / 60000);
        snprintf(s, sizeof(s), m >= 60 ? "%d / %dh%02d" : "%d / %d:%02d", pl_count(), m >= 60 ? m / 60 : m, m >= 60 ? m % 60 : (int)(pl_total_ms() / 1000 % 60));
        set_text(o_pl_info, s);
    }
    if (pl_current() != cur) {
        cur = pl_current();
        show_current();
    }
    first = false;
}

/* ----------------------------------------------------------------- build */
static void build_main(void)
{
    o_main = window(0, MAIN_H, "TABAMP");
    btn_t *b;
    lv_obj_t *o = button(o_main, 8, 5, 64, 39, I_POWER, NULL, on_power, NULL);
    b = lv_obj_get_user_data(o);
    b->dark = true;
    o = button(o_main, UI_W - 72, 5, 64, 39, I_SUN, NULL, on_brightness, NULL);
    b = lv_obj_get_user_data(o);
    b->dark = true;

    o = well(o_main, 12, TITLE_H, 312, 204);
    o_time = plain(o, 18, 14, 262, 64);
    lv_obj_add_flag(o_time, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o_time, time_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o_time, on_time, LV_EVENT_CLICKED, NULL);
    o_vis = pixels(o, 12, 90, VIS_W, VIS_H, &s_vis, &s_vis_db);
    lv_obj_add_flag(o_vis, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o_vis, on_vis, LV_EVENT_CLICKED, NULL);

    o = well(o_main, 336, TITLE_H, 372, 46);
    o_title = label(o, &font_text, C_LED, 8, 8, "");
    lv_obj_set_width(o_title, 356);
    lv_label_set_long_mode(o_title, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_set_style_anim_duration(o_title, lv_anim_speed(60), 0);

    int y = TITLE_H + 56;
    o = well(o_main, 336, y, 62, 36);
    o_kbps = label(o, &font_text, C_LED, 0, 3, "");
    lv_obj_set_width(o_kbps, 56);
    lv_obj_set_style_text_align(o_kbps, LV_TEXT_ALIGN_RIGHT, 0);
    label(o_main, &font_small, C_WHITE, 404, y + 10, "kbps");
    o = well(o_main, 452, y, 46, 36);
    o_khz = label(o, &font_text, C_LED, 0, 3, "");
    lv_obj_set_width(o_khz, 40);
    lv_obj_set_style_text_align(o_khz, LV_TEXT_ALIGN_RIGHT, 0);
    label(o_main, &font_small, C_WHITE, 504, y + 10, "kHz");
    o_stereo = label(o_main, &font_small, C_LED, 548, y + 10, "");
    o_usb = label(o_main, &font_small, C_GOLD, 0, 0, "");
    lv_obj_align(o_usb, LV_ALIGN_TOP_RIGHT, -12, y + 10);
    o_batt = label(o_main, &font_small, C_GOLD, 0, 0, "");
    lv_obj_align(o_batt, LV_ALIGN_TOP_RIGHT, -78, 16);

    y += 48;
    label(o_main, &font_small, C_WHITE, 336, y + 14, "VOL");
    o_vol = slider(o_main, 378, y, 330, 44, S_VOL, 0, 100, s_set.volume, on_volume, NULL);
    y += 50;
    label(o_main, &font_small, C_WHITE, 336, y + 14, "BAL");
    o_bal = slider(o_main, 378, y, 160, 44, S_BAL, -100, 100, s_set.eq.balance, on_balance, NULL);
    o_eqbtn = button(o_main, 546, y, 74, 46, I_TEXT, "EQ", on_panel, (void *)PANEL_EQ);
    o_dfxbtn = button(o_main, 624, y, 84, 46, I_TEXT, "DFX", on_panel, (void *)PANEL_DFX);

    y = TITLE_H + 216;
    o_seek = slider(o_main, 12, y, UI_W - 24, 48, S_SEEK, 0, 1000, 0, on_seek, NULL);
    lv_obj_add_event_cb(o_seek, on_seek, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(o_seek, on_seek, LV_EVENT_PRESS_LOST, NULL);

    y += 60;
    static const icon_t tr[] = { I_PREV, I_PLAY, I_PAUSE, I_STOP, I_NEXT };
    for (int i = 0; i < 5; i++) {
        button(o_main, 12 + i * 118, y, 114, 72, tr[i], NULL, on_transport, (void *)(uintptr_t)tr[i]);
    }
    button(o_main, 608, y, 100, 72, I_EJECT, NULL, on_files, NULL);
    y += 80;
    o_shuf = button(o_main, 12, y, 228, 54, I_TEXT, "SHUFFLE", on_shuffle, NULL);
    o_rep = button(o_main, 246, y, 228, 54, I_TEXT, "REPEAT", on_repeat, NULL);
    o_filesbtn = button(o_main, 480, y, 228, 54, I_TEXT, "FILES", on_files, NULL);
}

static void build_eq(void)
{
    o_eq = window(MAIN_H, EQ_H, "EQUALIZER");
    o_eq_led = button(o_eq, 12, TITLE_H, 110, 48, I_TEXT, "ON", on_eq_on, NULL);
    lv_obj_t *o = well(o_eq, 200, TITLE_H, GRAPH_W + 8, 48);
    o_graph = pixels(o, 4, 4, GRAPH_W, GRAPH_H, &s_graph, &s_graph_db);
    button(o_eq, 568, TITLE_H, 140, 48, I_TEXT, "PRESETS", on_presets, NULL);
    static const char *const names[] = { "PRE", "60", "170", "310", "600", "1K", "3K", "6K", "12K", "14K", "16K" };
    for (int i = 0; i <= EQ_BANDS; i++) {
        int x = i == 0 ? 16 : 92 + (i - 1) * 62;
        o_band[i] = slider(o_eq, x, TITLE_H + 60, 54, 166, S_BAND, -EQ_MAX_DB, EQ_MAX_DB,
                           i ? s_set.eq.band[i - 1] : s_set.eq.preamp, on_band, (void *)(uintptr_t)i);
        lv_obj_t *t = label(o_eq, &font_small, C_WHITE, x, TITLE_H + 231, names[i]);
        lv_obj_set_width(t, 54);
        lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    }
}

static void build_dfx(void)
{
    o_dfx = window(MAIN_H, EQ_H, "DFX");
    o_dfx_led = button(o_dfx, 12, TITLE_H, 110, 48, I_TEXT, "ON", on_dfx_on, NULL);
    lv_obj_t *t = label(o_dfx, &font_small, C_GOLD, 130, TITLE_H + 16, "AUDIO ENHANCER");
    lv_obj_set_width(t, 430);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    button(o_dfx, 568, TITLE_H, 140, 48, I_TEXT, "PRESETS", on_fx_presets, NULL);
    for (int i = 0; i < DFX_COUNT; i++) {
        int cx = 82 + i * 139;
        o_fx[i] = slider(o_dfx, cx - 27, TITLE_H + 60, 54, 166, S_BAND, 0, 10, s_set.dfx.amount[i], on_fx, (void *)(uintptr_t)i);
        t = label(o_dfx, &font_small, C_WHITE, cx - 68, TITLE_H + 231, fx_names[i]);
        lv_obj_set_width(t, 136);
        lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    }
}

static void build_playlist(void)
{
    o_pl = window(MAIN_H + EQ_H, 500, "PLAYLIST");
    lv_obj_t *w = well(o_pl, 12, TITLE_H, UI_W - 24, 300);
    o_scroll = plain(w, 2, 2, UI_W - 28, 296);
    lv_obj_add_flag(o_scroll, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(o_scroll, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(o_scroll, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_style_width(o_scroll, 8, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(o_scroll, lv_color_hex(C_GOLD), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(o_scroll, LV_OPA_COVER, LV_PART_SCROLLBAR);
    o_rows = plain(o_scroll, 0, 0, UI_W - 28, 1);
    lv_obj_add_flag(o_rows, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o_rows, list_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o_rows, on_row, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(o_rows, on_row, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(o_rows, on_row, LV_EVENT_LONG_PRESSED, NULL);
    o_b1 = button(o_pl, 12, 400, 136, 60, I_TEXT, "CLEAR", on_b1, NULL);
    o_b2 = button(o_pl, 154, 400, 136, 60, I_TEXT, "CURRENT", on_b2, NULL);
    o_b3 = button(o_pl, 296, 400, 136, 60, I_TEXT, "FILES", on_files, NULL);
    w = well(o_pl, 446, 406, 262, 48);
    o_pl_info = label(w, &font_text, C_LED, 0, 9, "0 / 0:00");
    lv_obj_set_width(o_pl_info, 250);
    lv_obj_set_style_text_align(o_pl_info, LV_TEXT_ALIGN_RIGHT, 0);
}

void ui_start(const char *root)
{
    settings_t in;
    if (plat_settings_load(&in, sizeof(in)) && in.magic == SET_MAGIC && in.repeat < 3) {
        s_set = in;
    } else if (plat_settings_load(&in, sizeof(settings_v1_t)) && in.magic == SET_MAGIC && in.repeat < 3) {
        in.dfx = s_set.dfx;     /* saved before there was DFX */
        s_set = in;
    }
    s_root = root;
    s_touch_at = plat_ms();
    o_scr = lv_screen_active();
    lv_obj_remove_flag(o_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(o_scr, lv_color_hex(C_BODY), 0);
    build_main();
    build_eq();
    build_dfx();
    build_playlist();
    modes_apply();
    eq_apply();
    dfx_apply();
    pane_update();
    layout();
    s_set_dirty = false;
    audio_out_volume(s_set.volume);
    plat_brightness(s_set.brightness);
    lv_timer_create(frame, 33, NULL);
}
