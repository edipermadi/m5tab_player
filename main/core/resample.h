/* Sample rate conversion for outputs with a fixed rate (USB headsets):
 * polyphase windowed sinc, 16-bit stereo. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define RS_TAPS  48
#define RS_BLOCK 256            /* most frames resample_run takes at once */

typedef struct {
    int in, out;                /* Hz */
    int up, down;               /* out / in in lowest terms */
    float *coef;                /* up rows of RS_TAPS */
    int have, phase;
    float x[2 * (RS_TAPS + RS_BLOCK)];
} resample_t;

/* Start from a zeroed resample_t. Cheap when the rates have not changed. */
bool resample_set(resample_t *r, int in_hz, int out_hz);
/* Room needed in out: resample_max(r, frames). Returns the frames made. */
int resample_run(resample_t *r, const int16_t *in, int frames, int16_t *out);
static inline int resample_max(const resample_t *r, int frames)
{
    return (int)((int64_t)frames * r->up / r->down) + 2;
}
void resample_free(resample_t *r);
