#include "playlist.h"
#include "text.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

typedef struct {
    uint32_t id;
    char *path, *title;
    int duration_ms;
    uint8_t meta;
    bool played;                /* in this shuffle round */
    bool seen;                  /* found by the running scan */
    uint32_t hash;              /* of path */
} ent_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static ent_t *s_e;
static int s_n, s_cap, s_cur = -1;
static uint32_t s_next_id = 1, s_ver, s_list_ver;
#define HIST 128
static uint32_t s_hist[HIST];   /* ids played before the current one */
static int s_nhist;

#define LOCK()   pthread_mutex_lock(&s_lock)
#define UNLOCK() pthread_mutex_unlock(&s_lock)

int pl_count(void) { return s_n; }
int pl_current(void) { return s_cur; }
uint32_t pl_version(void) { return s_ver; }
uint32_t pl_list_version(void) { return s_list_ver; }

/* FAT names compare without case; only ASCII is folded, like the SD card's own listing order */
static uint32_t path_hash(const char *p)
{
    uint32_t h = 2166136261u;
    for (; *p; p++) {
        uint8_t c = *p;
        h = (h ^ (c >= 'A' && c <= 'Z' ? c + 32 : c)) * 16777619u;
    }
    return h;
}

void pl_scan_begin(void)
{
    LOCK();
    for (int i = 0; i < s_n; i++) {
        s_e[i].seen = false;
    }
    UNLOCK();
}

bool pl_scan_found(const char *path)
{
    uint32_t h = path_hash(path);
    bool known = false;
    LOCK();
    for (int i = 0; i < s_n && !known; i++) {
        if (s_e[i].hash == h && strcasecmp(s_e[i].path, path) == 0) {
            s_e[i].seen = known = true;
        }
    }
    UNLOCK();
    return known || pl_add(path, NULL, 0);
}

void pl_scan_end(const char *dir)
{
    size_t n = strlen(dir);
    for (int i = pl_count() - 1; i >= 0; i--) {
        LOCK();
        bool gone = i < s_n && !s_e[i].seen && strncasecmp(s_e[i].path, dir, n) == 0 && s_e[i].path[n] == '/';
        UNLOCK();
        if (gone) {
            pl_remove(i);
        }
    }
}

bool pl_add(const char *path, const char *title, int duration_ms)
{
    char name[256];
    if (!title || !title[0]) {
        text_from_path(name, sizeof(name), path);
        title = name;
    }
    bool ok = false;
    LOCK();
    if (s_n == s_cap && s_n < PL_MAX) {
        int cap = s_cap ? s_cap * 2 : 64;
        ent_t *e = realloc(s_e, cap * sizeof(ent_t));
        if (e) {
            s_e = e;
            s_cap = cap;
        }
    }
    if (s_n < s_cap && s_n < PL_MAX) {
        ent_t e = { .id = s_next_id, .path = strdup(path), .title = strdup(title), .duration_ms = duration_ms,
                    .seen = true, .hash = path_hash(path),
                    .meta = duration_ms > 0 ? META_OK : META_NONE };
        if (e.path && e.title) {
            s_next_id++;
            s_e[s_n++] = e;
            s_ver++;
            s_list_ver++;
            ok = true;
        } else {
            free(e.path);
            free(e.title);
        }
    }
    UNLOCK();
    return ok;
}

void pl_remove(int i)
{
    LOCK();
    if (i >= 0 && i < s_n) {
        free(s_e[i].path);
        free(s_e[i].title);
        memmove(&s_e[i], &s_e[i + 1], (s_n - i - 1) * sizeof(ent_t));
        s_n--;
        if (i <= s_cur) {
            s_cur--;            /* if it was the current one, "next" is what followed it */
        }
        s_ver++;
        s_list_ver++;
    }
    UNLOCK();
}

void pl_clear(void)
{
    LOCK();
    for (int i = 0; i < s_n; i++) {
        free(s_e[i].path);
        free(s_e[i].title);
    }
    s_n = 0;
    s_cur = -1;
    s_nhist = 0;
    s_ver++;
    s_list_ver++;
    UNLOCK();
}

static void copy_out(const ent_t *e, pl_item_t *out)
{
    out->id = e->id;
    snprintf(out->path, sizeof(out->path), "%s", e->path);
    text_copy(out->title, sizeof(out->title), e->title);
    out->duration_ms = e->duration_ms;
    out->meta = e->meta;
}

bool pl_get(int i, pl_item_t *out)
{
    LOCK();
    bool ok = i >= 0 && i < s_n;
    if (ok) {
        copy_out(&s_e[i], out);
    }
    UNLOCK();
    return ok;
}

bool pl_row(int i, char *title, int cap, int *duration_ms, meta_t *meta)
{
    LOCK();
    bool ok = i >= 0 && i < s_n;
    if (ok) {
        text_copy(title, cap, s_e[i].title);
        *duration_ms = s_e[i].duration_ms;
        *meta = s_e[i].meta;
    }
    UNLOCK();
    return ok;
}

void pl_set_meta(uint32_t id, const char *title, int duration_ms, meta_t meta)
{
    LOCK();
    for (int i = 0; i < s_n; i++) {
        if (s_e[i].id == id) {
            char *t = title && title[0] ? strdup(title) : NULL;
            if (t) {
                free(s_e[i].title);
                s_e[i].title = t;
            }
            if (duration_ms > 0) {
                s_e[i].duration_ms = duration_ms;
            }
            s_e[i].meta = meta;
            s_ver++;
            break;
        }
    }
    UNLOCK();
}

bool pl_next_unknown(pl_item_t *out)
{
    bool ok = false;
    LOCK();
    for (int i = 0; i < s_n && !ok; i++) {
        if (s_e[i].meta == META_NONE) {
            copy_out(&s_e[i], out);
            ok = true;
        }
    }
    UNLOCK();
    return ok;
}

int64_t pl_total_ms(void)
{
    int64_t t = 0;
    LOCK();
    for (int i = 0; i < s_n; i++) {
        t += s_e[i].duration_ms;
    }
    UNLOCK();
    return t;
}

static void push_history(void)
{
    if (s_cur >= 0 && s_cur < s_n) {
        if (s_nhist == HIST) {
            memmove(s_hist, s_hist + 1, (HIST - 1) * sizeof(s_hist[0]));
            s_nhist--;
        }
        s_hist[s_nhist++] = s_e[s_cur].id;
    }
}

static void set_current(int i)
{
    s_cur = i >= 0 && i < s_n ? i : -1;
    if (s_cur >= 0) {
        s_e[s_cur].played = true;
    }
    s_ver++;
}

void pl_set_current(int i)
{
    LOCK();
    if (i != s_cur) {
        push_history();
    }
    set_current(i);
    UNLOCK();
}

int pl_step(int dir, bool shuffle, bool wrap)
{
    int to = -1;
    LOCK();
    if (s_n == 0) {
        /* nothing */
    } else if (shuffle && dir < 0) {
        while (s_nhist > 0 && to < 0) {
            uint32_t id = s_hist[--s_nhist];
            for (int i = 0; i < s_n; i++) {
                if (s_e[i].id == id && i != s_cur) {
                    to = i;
                    break;
                }
            }
        }
        if (to < 0) {
            to = s_cur < 0 ? 0 : s_cur;
        }
    } else if (shuffle) {
        int left = 0;
        for (int i = 0; i < s_n; i++) {
            left += !s_e[i].played;
        }
        if (left == 0 && wrap) {
            for (int i = 0; i < s_n; i++) {
                s_e[i].played = i == s_cur && s_n > 1;
            }
            left = s_n > 1 && s_cur >= 0 ? s_n - 1 : s_n;
        }
        if (left > 0) {
            int k = rand() % left;
            for (int i = 0; i < s_n; i++) {
                if (!s_e[i].played && k-- == 0) {
                    to = i;
                    break;
                }
            }
            push_history();
        } else {
            for (int i = 0; i < s_n; i++) {
                s_e[i].played = false;      /* a new round, the next time play is pressed */
            }
        }
    } else {
        to = s_cur + dir;
        if (to >= s_n) {
            to = wrap ? 0 : -1;
        } else if (to < 0) {
            to = wrap ? s_n - 1 : 0;
        }
    }
    if (to >= 0) {
        set_current(to);
    }
    UNLOCK();
    return to;
}

/* ------------------------------------------------------------------- M3U */
bool pl_load_m3u(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    char line[600], title[256] = "", full[1100];
    int dur = 0;
    const char *slash = strrchr(path, '/');
    int dir = slash ? (int)(slash - path) : 0;
    while (fgets(line, sizeof(line), f)) {
        char *s = line;
        if ((uint8_t)s[0] == 0xEF && (uint8_t)s[1] == 0xBB && (uint8_t)s[2] == 0xBF) {
            s += 3;
        }
        s[strcspn(s, "\r\n")] = 0;
        if (strncmp(s, "#EXTINF:", 8) == 0) {
            dur = atoi(s + 8);
            char *c = strchr(s, ',');
            text_copy(title, sizeof(title), c ? c + 1 : "");
        } else if (s[0] && s[0] != '#') {
            for (char *p = s; *p; p++) {
                if (*p == '\\') {
                    *p = '/';
                }
            }
            if (s[0] == '/') {
                snprintf(full, sizeof(full), "%s", s);
            } else {
                snprintf(full, sizeof(full), "%.*s/%s", dir, path, s);
            }
            if (text_is_audio(full) && strlen(full) < sizeof(((pl_item_t *)0)->path)) {
                pl_add(full, title, dur > 0 ? dur * 1000 : 0);
            }
            title[0] = 0;
            dur = 0;
        }
    }
    fclose(f);
    return true;
}

bool pl_save_m3u(const char *path)
{
    /* written beside the old one first: pulling the plug leaves a whole list */
    char tmp[300];
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f) {
        return false;
    }
    bool ok = fputs("#EXTM3U\n", f) >= 0;
    pl_item_t *it = malloc(sizeof(*it));
    for (int i = 0; it && ok && pl_get(i, it); i++) {
        ok = fprintf(f, "#EXTINF:%d,%s\n%s\n", it->meta == META_OK ? (it->duration_ms + 500) / 1000 : -1,
                     it->title, it->path) > 0;
    }
    ok = it && ok;
    free(it);
    ok = fclose(f) == 0 && ok;
    if (ok) {
        unlink(path);                       /* FAT's rename does not replace */
        ok = rename(tmp, path) == 0;
    }
    return ok;
}
