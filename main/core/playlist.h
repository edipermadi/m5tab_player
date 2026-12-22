/* The playlist. Every call locks; items are handed out as copies. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define PL_MAX 5000

typedef enum { META_NONE, META_OK, META_BAD } meta_t;

typedef struct {
    uint32_t id;                /* stays with the track when others are removed */
    char path[512];
    char title[256];
    int duration_ms;            /* 0 = not known yet */
    meta_t meta;
} pl_item_t;

int pl_count(void);
bool pl_add(const char *path, const char *title, int duration_ms);  /* title NULL: from the name */
void pl_remove(int i);
/* Bring the list in line with a folder: begin, found for every file there
 * (adds the new ones), end drops tracks under dir that were not found. */
void pl_scan_begin(void);
bool pl_scan_found(const char *path);
void pl_scan_end(const char *dir);
void pl_clear(void);
bool pl_get(int i, pl_item_t *out);
/* only what a list row shows */
bool pl_row(int i, char *title, int cap, int *duration_ms, meta_t *meta);
void pl_set_meta(uint32_t id, const char *title, int duration_ms, meta_t meta);
/* first track without metadata, false if none */
bool pl_next_unknown(pl_item_t *out);
int64_t pl_total_ms(void);

int pl_current(void);           /* -1 = none */
void pl_set_current(int i);
/* The track after (dir 1) or before (dir -1) the current one; -1 at the end.
 * wrap: go round. shuffle: random, each track once before any repeats. */
int pl_step(int dir, bool shuffle, bool wrap);

uint32_t pl_version(void);      /* changes with the list or its metadata */
uint32_t pl_list_version(void); /* changes with the list only */

bool pl_load_m3u(const char *path);     /* appends */
bool pl_save_m3u(const char *path);
