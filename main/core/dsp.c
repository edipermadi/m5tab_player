#include "dsp.h"
#include <math.h>
#include <pthread.h>
#include <string.h>

/* Winamp's bands */
const int eq_freq[EQ_BANDS] = { 60, 170, 310, 600, 1000, 3000, 6000, 12000, 14000, 16000 };
static const float eq_q[EQ_BANDS] = { 0.9f, 1.1f, 1.2f, 1.3f, 1.0f, 1.0f, 1.1f, 2.5f, 4.0f, 3.0f };

typedef struct { float b0, b1, b2, a1, a2; } biquad_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static dsp_params_t s_set;
static dfx_params_t s_set_dfx;
static volatile bool s_dirty = true;

/* audio thread only */
static dsp_params_t s_cur;
static dfx_params_t s_dfx;
static biquad_t s_bq[EQ_BANDS];
static float s_z[EQ_BANDS][2][2];
static int s_n, s_idx[EQ_BANDS], s_rate;
static float s_pre = 1, s_gl = 1, s_gr = 1;

#define TAP_N 16384     /* power of two, more than latency + SPEC_N */
static int16_t s_tap[TAP_N];
static volatile uint32_t s_tap_at;

/* RBJ cookbook peaking filter */
static biquad_t peaking(float hz, float q, float db, float rate)
{
    float a = powf(10.0f, db / 40.0f), w = 2 * (float)M_PI * hz / rate;
    float al = sinf(w) / (2 * q), c = cosf(w), a0 = 1 + al / a;
    return (biquad_t){ (1 + al * a) / a0, -2 * c / a0, (1 - al * a) / a0, -2 * c / a0, (1 - al / a) / a0 };
}

void dsp_set(const dsp_params_t *p)
{
    pthread_mutex_lock(&s_lock);
    s_set = *p;
    s_dirty = true;
    pthread_mutex_unlock(&s_lock);
}

void dsp_set_dfx(const dfx_params_t *p)
{
    pthread_mutex_lock(&s_lock);
    s_set_dfx = *p;
    s_dirty = true;
    pthread_mutex_unlock(&s_lock);
}

static void update(int rate)
{
    pthread_mutex_lock(&s_lock);
    s_cur = s_set;
    s_dfx = s_set_dfx;
    s_dirty = false;
    pthread_mutex_unlock(&s_lock);
    s_rate = rate;
    dfx_setup(&s_dfx, rate);
    s_n = 0;
    for (int i = 0; i < EQ_BANDS; i++) {
        if (s_cur.on && s_cur.band[i] && eq_freq[i] < rate * 0.45f) {
            s_bq[i] = peaking(eq_freq[i], eq_q[i], s_cur.band[i], rate);
            s_idx[s_n++] = i;
        } else {
            memset(s_z[i], 0, sizeof(s_z[i]));
        }
    }
    s_pre = s_cur.on ? powf(10.0f, s_cur.preamp / 20.0f) : 1.0f;
    s_gl = s_cur.balance > 0 ? (100 - s_cur.balance) / 100.0f : 1.0f;
    s_gr = s_cur.balance < 0 ? (100 + s_cur.balance) / 100.0f : 1.0f;
}

/* linear to 0.85 of full scale, then bends over instead of clipping hard */
static inline float soft(float x)
{
    const float k = 27853.0f, room = 32767.0f - k;
    float a = fabsf(x);
    if (a <= k) {
        return x;
    }
    float t = (a - k) / room;
    a = k + room * (t / (1 + t));
    return x < 0 ? -a : a;
}

/* one channel of a block: preamp and bands */
static void equalize(float *x, const int16_t *p, int n, int ch)
{
    for (int i = 0; i < n; i++) {
        x[i] = p[2 * i] * s_pre;
    }
    for (int k = 0; k < s_n; k++) {
        const biquad_t q = s_bq[s_idx[k]];
        float *z = s_z[s_idx[k]][ch], z0 = z[0], z1 = z[1];
        for (int i = 0; i < n; i++) {
            float in = x[i], y = q.b0 * in + z0;
            z0 = q.b1 * in - q.a1 * y + z1;
            z1 = q.b2 * in - q.a2 * y;
            x[i] = y;
        }
        /* no denormals in silence */
        z[0] = fabsf(z0) < 1e-15f ? 0 : z0;
        z[1] = fabsf(z1) < 1e-15f ? 0 : z1;
    }
}

void dsp_process(int16_t *s, int frames, int rate)
{
    if (s_dirty || rate != s_rate) {
        update(rate);
    }
    bool loud = s_n > 0 || s_pre != 1.0f || s_dfx.on;
    if (loud || s_gl != 1.0f || s_gr != 1.0f) {
        for (int at = 0; at < frames; at += 64) {
            float x[2][64];
            int n = frames - at < 64 ? frames - at : 64;
            int16_t *p = s + 2 * at;
            for (int ch = 0; ch < 2; ch++) {
                equalize(x[ch], p + ch, n, ch);
            }
            if (s_dfx.on) {
                for (int i = 0; i < n; i++) {
                    x[0][i] *= 1 / 32768.0f;
                    x[1][i] *= 1 / 32768.0f;
                }
                dfx_process(x[0], x[1], n);
                for (int i = 0; i < n; i++) {
                    x[0][i] *= 32768.0f;
                    x[1][i] *= 32768.0f;
                }
            }
            for (int i = 0; i < n; i++) {
                p[2 * i] = (int16_t)((loud ? soft(x[0][i]) : x[0][i]) * s_gl);
                p[2 * i + 1] = (int16_t)((loud ? soft(x[1][i]) : x[1][i]) * s_gr);
            }
        }
    }
    uint32_t at = s_tap_at;
    for (int i = 0; i < frames; i++) {
        s_tap[(at + i) & (TAP_N - 1)] = (s[2 * i] + s[2 * i + 1]) / 2;
    }
    s_tap_at = at + frames;
}

void dsp_tap_clear(void)
{
    memset(s_tap, 0, sizeof(s_tap));
}

float dsp_curve_db(const dsp_params_t *p, float hz)
{
    /* the same filters' analog-style response, in terms of sin^2(w/2): the usual
       cosine form loses all its digits to cancellation at low frequencies */
    const double rate = 48000;
    double s = sin(M_PI * hz / rate), phi = s * s, db = p->preamp;
    for (int i = 0; i < EQ_BANDS; i++) {
        if (p->band[i]) {
            double a = pow(10, p->band[i] / 40.0), w = 2 * M_PI * eq_freq[i] / rate;
            double s0 = sin(w / 2), phi0 = s0 * s0, al = sin(w) / (2 * eq_q[i]);
            double x = 4 * (phi - phi0) * (phi - phi0), y = 4 * al * al * phi * (1 - phi);
            db += 10 * log10((x + y * a * a) / (x + y / (a * a)));
        }
    }
    return (float)db;
}

void dsp_tap_read(float out[SPEC_N], int latency)
{
    if (latency > TAP_N - 2 * SPEC_N) {
        latency = TAP_N - 2 * SPEC_N;
    }
    uint32_t at = s_tap_at - latency - SPEC_N;
    for (int i = 0; i < SPEC_N; i++) {
        out[i] = s_tap[(at + i) & (TAP_N - 1)] / 32768.0f;
    }
}

void dsp_spectrum(const float in[SPEC_N], int rate, float *bars, int nbars)
{
    static float win[SPEC_N], cs[SPEC_N / 2], sn[SPEC_N / 2], re[SPEC_N], im[SPEC_N];
    static bool ready;
    if (!ready) {
        for (int i = 0; i < SPEC_N; i++) {
            win[i] = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / SPEC_N);
        }
        for (int i = 0; i < SPEC_N / 2; i++) {
            cs[i] = cosf(2 * (float)M_PI * i / SPEC_N);
            sn[i] = -sinf(2 * (float)M_PI * i / SPEC_N);
        }
        ready = true;
    }
    for (int i = 0, j = 0; i < SPEC_N; i++) {
        re[j] = in[i] * win[i];
        im[j] = 0;
        int m = SPEC_N >> 1;
        while (m && (j & m)) {
            j ^= m;
            m >>= 1;
        }
        j |= m;
    }
    for (int len = 2; len <= SPEC_N; len <<= 1) {
        int h = len / 2, step = SPEC_N / len;
        for (int i = 0; i < SPEC_N; i += len) {
            for (int k = 0; k < h; k++) {
                float wr = cs[k * step], wi = sn[k * step];
                int a = i + k, b = a + h;
                float tr = re[b] * wr - im[b] * wi, ti = re[b] * wi + im[b] * wr;
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr; im[a] += ti;
            }
        }
    }
    float f = 50.0f, mul = powf(16000.0f / 50.0f, 1.0f / nbars), hz = (float)rate / SPEC_N;
    for (int b = 0; b < nbars; b++) {
        int lo = (int)(f / hz + 0.5f), hi = (int)(f * mul / hz + 0.5f);
        lo = lo < 1 ? 1 : lo;
        hi = hi <= lo ? lo + 1 : hi;
        float peak = 0;
        for (int k = lo; k < hi && k < SPEC_N / 2; k++) {
            float p = re[k] * re[k] + im[k] * im[k];
            peak = p > peak ? p : peak;
        }
        /* full-scale sine = 0 dB; +3 dB an octave, as music falls off upwards */
        float db = 10 * log10f(peak * 16.0f / ((float)SPEC_N * SPEC_N) + 1e-12f) + 3.0f * log2f(f / 1000.0f);
        float v = (db + 62.0f) / 56.0f;
        bars[b] = v < 0 ? 0 : v > 1 ? 1 : v;
        f *= mul;
    }
}
