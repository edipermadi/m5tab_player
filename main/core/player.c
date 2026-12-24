/* The audio thread (open, decode, equalize, write) and a worker that scans
 * folders, reads tags and saves the list. */
#include "player.h"
#include "platform.h"
#include "dsp.h"
#include "playlist.h"
#include "text.h"
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#define CHUNK 2880          /* 60 ms at 48 kHz: the longest Opus packet group we take at once */
#define SLEEP_AFTER_S 3     /* paused or stopped this long: sound output off */

typedef enum { CMD_NONE, CMD_OPEN, CMD_STOP, CMD_NEXT, CMD_PREV } cmd_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_cond = PTHREAD_COND_INITIALIZER;
static cmd_t s_cmd;
static int s_open_index = -1, s_seek_ms = -1;
static bool s_shuffle;
static repeat_t s_repeat;
static player_status_t s_st;

static pthread_mutex_t s_job_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { char path[512]; bool play; } s_job[8];
static int s_njobs;
static char s_list_file[128], s_music_dir[128];
static volatile bool s_busy;

static void command(cmd_t c, int index)
{
    pthread_mutex_lock(&s_lock);
    s_cmd = c;
    s_open_index = index;
    s_seek_ms = -1;
    pthread_cond_signal(&s_cond);
    pthread_mutex_unlock(&s_lock);
}

void player_play_index(int i) { command(CMD_OPEN, i); }
void player_stop(void) { command(CMD_STOP, 0); }
void player_next(void) { command(CMD_NEXT, 0); }
void player_prev(void) { command(CMD_PREV, 0); }

void player_play(void)
{
    pthread_mutex_lock(&s_lock);
    if (s_st.state == PS_PAUSED) {
        s_st.state = PS_PLAYING;
    } else {
        int cur = pl_current();
        s_cmd = CMD_OPEN;
        s_open_index = cur < 0 ? 0 : cur;
        s_seek_ms = -1;
    }
    pthread_cond_signal(&s_cond);
    pthread_mutex_unlock(&s_lock);
}

void player_pause(void)
{
    pthread_mutex_lock(&s_lock);
    if (s_st.state != PS_STOPPED) {
        s_st.state = s_st.state == PS_PAUSED ? PS_PLAYING : PS_PAUSED;
    }
    pthread_cond_signal(&s_cond);
    pthread_mutex_unlock(&s_lock);
}

void player_seek(int ms)
{
    pthread_mutex_lock(&s_lock);
    if (s_st.state != PS_STOPPED) {
        s_seek_ms = ms;
        s_st.pos_ms = ms;
    }
    pthread_cond_signal(&s_cond);
    pthread_mutex_unlock(&s_lock);
}

void player_set_mode(bool shuffle, repeat_t repeat)
{
    pthread_mutex_lock(&s_lock);
    s_shuffle = shuffle;
    s_repeat = repeat;
    pthread_mutex_unlock(&s_lock);
}

void player_status(player_status_t *st)
{
    pthread_mutex_lock(&s_lock);
    *st = s_st;
    pthread_mutex_unlock(&s_lock);
    st->scanning = s_busy;
}

static void full_title(char *out, size_t cap, const track_info_t *in, const char *fallback)
{
    if (in->title[0] && in->artist[0]) {
        char t[330];
        snprintf(t, sizeof(t), "%s - %s", in->artist, in->title);
        text_copy(out, cap, t);
    } else {
        text_copy(out, cap, in->title[0] ? in->title : fallback);
    }
}

static void audio_thread(void *arg)
{
    (void)arg;
    static int16_t pcm[CHUNK * 2];
    static pl_item_t it;
    decoder_t *dec = NULL;
    int failures = 0;

    for (;;) {
        bool asleep = false;
        pthread_mutex_lock(&s_lock);
        while (s_cmd == CMD_NONE && s_st.state != PS_PLAYING && !(dec && s_seek_ms >= 0)) {
            if (asleep) {
                pthread_cond_wait(&s_cond, &s_lock);
                continue;
            }
            struct timespec t;
            clock_gettime(CLOCK_REALTIME, &t);
            t.tv_sec += SLEEP_AFTER_S;
            if (pthread_cond_timedwait(&s_cond, &s_lock, &t) == ETIMEDOUT) {
                asleep = true;
                pthread_mutex_unlock(&s_lock);
                audio_out_sleep();
                pthread_mutex_lock(&s_lock);
            }
        }
        cmd_t cmd = s_cmd;
        int index = s_open_index, seek = s_seek_ms;
        bool shuffle = s_shuffle;
        repeat_t repeat = s_repeat;
        play_state_t state = s_st.state;
        s_cmd = CMD_NONE;
        s_seek_ms = -1;
        pthread_mutex_unlock(&s_lock);

        if (cmd != CMD_NONE) {
            if (cmd == CMD_STOP) {
                index = -1;
            } else if (cmd == CMD_OPEN) {
                pl_set_current(index);
            } else {
                index = pl_step(cmd == CMD_NEXT ? 1 : -1, shuffle, true);
                /* prev/next on a stopped player only moves, as in Winamp */
                if (state == PS_STOPPED) {
                    index = -1;
                }
            }
            failures = 0;
        }

        if (cmd == CMD_NONE && !dec) {
            pthread_mutex_lock(&s_lock);
            s_st.state = PS_STOPPED;
            pthread_mutex_unlock(&s_lock);
            continue;
        }
        if (cmd == CMD_NONE) {
            if (seek >= 0) {
                decoder_seek(dec, seek);
                if (state == PS_PAUSED) {
                    continue;
                }
            }
            int n = decoder_read(dec, pcm, CHUNK);
            if (n > 0) {
                int rate = s_st.info.rate;
                dsp_process(pcm, n, rate);
                audio_out_write(pcm, n);
                int pos = decoder_pos_ms(dec) - (int)((int64_t)audio_out_latency() * 1000 / rate);
                int kbps = decoder_kbps(dec);
                pthread_mutex_lock(&s_lock);
                if (s_seek_ms < 0 && s_cmd == CMD_NONE) {
                    s_st.pos_ms = pos < 0 ? 0 : pos;
                    s_st.kbps = kbps;
                }
                pthread_mutex_unlock(&s_lock);
                failures = 0;
                continue;
            }
            index = repeat == REPEAT_ONE ? pl_current() : pl_step(1, shuffle, repeat == REPEAT_ALL);
        }

        /* open tracks until one plays */
        decoder_close(dec);
        dec = NULL;
        track_info_t info;
        while (index >= 0) {
            if (pl_get(index, &it)) {
                dec = decoder_open(it.path, 32 * 1024, &info);
                if (dec && !audio_out_set_rate(info.rate)) {
                    decoder_close(dec);
                    dec = NULL;
                }
                if (dec) {
                    break;
                }
                pl_set_meta(it.id, NULL, 0, META_BAD);
            }
            pthread_mutex_lock(&s_lock);
            s_st.errors++;
            bool interrupted = s_cmd != CMD_NONE;
            pthread_mutex_unlock(&s_lock);
            if (interrupted || ++failures >= pl_count()) {
                break;
            }
            index = pl_step(1, shuffle, repeat == REPEAT_ALL);
        }
        if (dec) {
            char title[256], name[256];
            text_from_path(name, sizeof(name), it.path);
            full_title(title, sizeof(title), &info, name);
            pl_set_meta(it.id, title, info.duration_ms, META_OK);
            pthread_mutex_lock(&s_lock);
            s_st.info = info;
            strcpy(s_st.title, title);
            s_st.kbps = info.kbps;
            s_st.pos_ms = 0;
            s_st.state = PS_PLAYING;
            pthread_mutex_unlock(&s_lock);
        } else {
            dsp_tap_clear();
            pthread_mutex_lock(&s_lock);
            s_st.state = PS_STOPPED;
            s_st.pos_ms = 0;
            pthread_mutex_unlock(&s_lock);
        }
    }
}

/* ---------------------------------------------------------------- worker */
typedef struct { char **v; int n, cap; } names_t;

static int by_name(const void *a, const void *b)
{
    return strcasecmp(*(char *const *)a, *(char *const *)b);
}

static bool scan_dir(const char *dir, int depth, bool merge)
{
    DIR *d = opendir(dir);
    if (!d) {
        return false;
    }
    names_t files = {0}, dirs = {0};
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') {
            continue;
        }
        names_t *to = e->d_type == DT_DIR ? &dirs : text_is_audio(e->d_name) ? &files : NULL;
        if (!to) {
            continue;
        }
        if (to->n == to->cap) {
            int cap = to->cap ? to->cap * 2 : 32;
            char **v = realloc(to->v, cap * sizeof(char *));
            if (!v) {
                break;
            }
            to->v = v;
            to->cap = cap;
        }
        char *name = strdup(e->d_name);
        if (name) {
            to->v[to->n++] = name;
        }
    }
    closedir(d);
    if (files.n) {
        qsort(files.v, files.n, sizeof(char *), by_name);
    }
    if (dirs.n) {
        qsort(dirs.v, dirs.n, sizeof(char *), by_name);
    }
    char *path = malloc(512);
    bool ok = path != NULL;
    for (int i = 0; i < files.n; i++) {
        if (path && snprintf(path, 512, "%s/%s", dir, files.v[i]) < 512) {
            if (merge) {
                pl_scan_found(path);
            } else {
                pl_add(path, NULL, 0);
            }
        }
        free(files.v[i]);
    }
    for (int i = 0; i < dirs.n; i++) {
        if (path && depth < 8 && snprintf(path, 512, "%s/%s", dir, dirs.v[i]) < 512) {
            ok = scan_dir(path, depth + 1, merge) && ok;
        }
        free(dirs.v[i]);
    }
    free(path);
    free(files.v);
    free(dirs.v);
    return ok;
}

void player_add(const char *path, bool play)
{
    pthread_mutex_lock(&s_job_lock);
    if (s_njobs < 8) {
        text_copy(s_job[s_njobs].path, sizeof(s_job[0].path), path);
        s_job[s_njobs++].play = play;
        s_busy = true;
    }
    pthread_mutex_unlock(&s_job_lock);
}

static void add_path(const char *path)
{
    struct stat st;
    if (text_has_ext(path, "m3u") || text_has_ext(path, "m3u8")) {
        pl_load_m3u(path);
    } else if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        scan_dir(path, 0, false);
    } else if (text_is_audio(path)) {
        pl_add(path, NULL, 0);
    }
}

static void worker_thread(void *arg)
{
    (void)arg;
    static pl_item_t it;
    static char path[512];
    /* the saved list keeps the order, titles and times; then whatever changed
       in the music folder. Nothing is dropped unless all of it could be read. */
    bool had_list = pl_load_m3u(s_list_file);
    uint32_t saved = had_list ? pl_list_version() : 0, quiet_since = plat_ms();
    pl_scan_begin();
    if (scan_dir(s_music_dir, 0, true)) {
        pl_scan_end(s_music_dir);
    }
    uint32_t seen = pl_list_version();
    bool tags = false;          /* tags read since the last save */
    for (;;) {
        bool job = false, play = false;
        pthread_mutex_lock(&s_job_lock);
        if (s_njobs) {
            strcpy(path, s_job[0].path);
            play = s_job[0].play;
            memmove(&s_job[0], &s_job[1], --s_njobs * sizeof(s_job[0]));
            job = true;
        }
        s_busy = job;
        pthread_mutex_unlock(&s_job_lock);
        if (job) {
            int before = pl_count();
            add_path(path);
            if (play && pl_count() > before) {
                player_play_index(before);
            }
            continue;
        }
        if (pl_next_unknown(&it)) {
            track_info_t info;
            decoder_t *d = decoder_open(it.path, 4096, &info);
            if (d) {
                char title[256], name[256];
                text_from_path(name, sizeof(name), it.path);
                full_title(title, sizeof(title), &info, name);
                pl_set_meta(it.id, title, info.duration_ms, META_OK);
                decoder_close(d);
            } else {
                pl_set_meta(it.id, NULL, 0, META_BAD);
            }
            tags = true;
            plat_sleep_ms(5);
            continue;
        }
        uint32_t v = pl_list_version();
        if (v != seen) {
            seen = v;
            quiet_since = plat_ms();
        }
        if ((v != saved || tags) && plat_ms() - quiet_since > 2000) {
            pl_save_m3u(s_list_file);
            saved = v;
            tags = false;
        }
        plat_sleep_ms(100);
    }
}

bool player_init(const char *list_file, const char *music_dir)
{
    snprintf(s_list_file, sizeof(s_list_file), "%s", list_file);
    snprintf(s_music_dir, sizeof(s_music_dir), "%s", music_dir);
    s_busy = true;
    return plat_thread(audio_thread, NULL, "audio", THREAD_AUDIO) &&
           plat_thread(worker_thread, NULL, "worker", THREAD_WORKER);
}
