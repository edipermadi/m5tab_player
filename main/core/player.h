#pragma once
#include <stdbool.h>
#include "decoder.h"

typedef enum { PS_STOPPED, PS_PLAYING, PS_PAUSED } play_state_t;
typedef enum { REPEAT_OFF, REPEAT_ALL, REPEAT_ONE } repeat_t;

typedef struct {
    play_state_t state;
    int pos_ms, kbps;
    track_info_t info;          /* the open track */
    char title[256];            /* "Artist - Title", or the file name */
    unsigned errors;            /* files that would not play, counted up */
    bool scanning;              /* a folder is being added */
} player_status_t;

/* list_file: the playlist is loaded from here and saved back on changes.
 * music_dir: scanned at every start; new files are added, missing ones dropped. */
bool player_init(const char *list_file, const char *music_dir);
void player_play_index(int i);
void player_play(void);         /* start, resume or restart, as Winamp's play button */
void player_pause(void);        /* toggles */
void player_stop(void);
void player_next(void);
void player_prev(void);
void player_seek(int ms);
void player_set_mode(bool shuffle, repeat_t repeat);
void player_status(player_status_t *st);
/* add a file, .m3u or folder (with what is under it) in the background;
 * play: then play the first one added */
void player_add(const char *path, bool play);
