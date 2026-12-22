#include "resample.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI_F 3.14159265f
#define KAISER_BETA 7.0f        /* about 70 dB */

static float bessel_i0(float x)
{
    float sum = 1, term = 1;
    for (int k = 1; k < 30 && term > sum * 1e-7f; k++) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

static void restart(resample_t *r)
{
    /* silence before the first sample */
    memset(r->x, 0, sizeof(r->x));
    r->have = RS_TAPS / 2 - 1;
    r->phase = 0;
}

bool resample_set(resample_t *r, int in_hz, int out_hz)
{
    if (r->coef && r->in == in_hz && r->out == out_hz) {
        return true;
    }
    resample_free(r);
    if (in_hz <= 0 || out_hz <= 0) {
        return false;
    }
    int a = in_hz, b = out_hz;
    while (b) {
        int t = a % b;
        a = b;
        b = t;
    }
    int up = out_hz / a, down = in_hz / a;
    float *c = malloc((size_t)up * RS_TAPS * sizeof(float));
    if (!c) {
        return false;
    }
    /* cut off at half the lower of the two rates */
    float fc = out_hz < in_hz ? (float)out_hz / in_hz : 1.0f;
    float i0 = bessel_i0(KAISER_BETA);
    for (int p = 0; p < up; p++) {
        float *row = c + p * RS_TAPS, sum = 0;
        for (int t = 0; t < RS_TAPS; t++) {
            float u = t - (RS_TAPS / 2 - 1) - (float)p / up;
            float w = u / (RS_TAPS / 2);
            w = w * w < 1 ? bessel_i0(KAISER_BETA * sqrtf(1 - w * w)) / i0 : 1 / i0;
            float s = fabsf(u) < 1e-6f ? 1 : sinf(PI_F * fc * u) / (PI_F * fc * u);
            row[t] = s * w;
            sum += row[t];
        }
        for (int t = 0; t < RS_TAPS; t++) {
            row[t] /= sum;
        }
    }
    r->in = in_hz;
    r->out = out_hz;
    r->up = up;
    r->down = down;
    r->coef = c;
    restart(r);
    return true;
}

static int16_t clip(float v)
{
    return v >= 32767 ? 32767 : v <= -32768 ? -32768 : (int16_t)lrintf(v);
}

int resample_run(resample_t *r, const int16_t *in, int frames, int16_t *out)
{
    float *x = r->x + 2 * r->have;
    for (int i = 0; i < 2 * frames; i++) {
        x[i] = in[i];
    }
    r->have += frames;
    int at = 0, n = 0;
    while (at + RS_TAPS <= r->have) {
        const float *c = r->coef + r->phase * RS_TAPS, *s = r->x + 2 * at;
        float left = 0, right = 0;
        for (int t = 0; t < RS_TAPS; t++) {
            left += c[t] * s[2 * t];
            right += c[t] * s[2 * t + 1];
        }
        out[2 * n] = clip(left);
        out[2 * n + 1] = clip(right);
        n++;
        r->phase += r->down;
        at += r->phase / r->up;
        r->phase %= r->up;
    }
    r->have -= at;
    memmove(r->x, r->x + 2 * at, (size_t)r->have * 2 * sizeof(float));
    return n;
}

void resample_free(resample_t *r)
{
    free(r->coef);
    memset(r, 0, sizeof(*r));
}
