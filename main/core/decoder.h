/* One open track: MP3 (minimp3) or Ogg Opus (opusfile), as 16-bit stereo. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    char title[160], artist[160];   /* empty when the file has no tags */
    const char *codec;              /* "MP3", "OPUS" */
    int rate, channels, kbps;       /* kbps: average */
    int duration_ms;
} track_info_t;

typedef struct decoder decoder_t;

/* NULL if it is not a playable file. buf_size: file buffer. */
decoder_t *decoder_open(const char *path, int buf_size, track_info_t *info);
void decoder_close(decoder_t *d);
/* frames decoded into out (stereo), 0 at the end, -1 on error.
 * max_frames must be at least DECODER_MIN_FRAMES. */
#define DECODER_MIN_FRAMES 1152
int decoder_read(decoder_t *d, int16_t *out, int max_frames);
bool decoder_seek(decoder_t *d, int ms);
int decoder_pos_ms(const decoder_t *d);
int decoder_kbps(decoder_t *d);     /* now */
