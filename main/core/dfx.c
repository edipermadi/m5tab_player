#include "dfx.h"
#include <math.h>
#include <string.h>

typedef struct { float b0, b1, b2, a1, a2; } coef_t;
typedef struct { float z0, z1; } state_t;

static float s_k[DFX_COUNT];            /* 0..1 */
static int s_rate;

static inline float bq(const coef_t *c, state_t *s, float x)
{
    float y = c->b0 * x + s->z0;
    s->z0 = c->b1 * x - c->a1 * y + s->z1;
    s->z1 = c->b2 * x - c->a2 * y;
    return y;
}

/* second-order Butterworth low- or high-pass */
static coef_t filter(float hz, float rate, bool high)
{
    if (hz > rate * 0.45f) {
        hz = rate * 0.45f;
    }
    float w = 2 * (float)M_PI * hz / rate, c = cosf(w), al = sinf(w) * 0.70710678f, a0 = 1 + al;
    float b = (high ? 1 + c : 1 - c) / 2 / a0;
    return (coef_t){ b, high ? -2 * b : 2 * b, b, -2 * c / a0, (1 - al) / a0 };
}

/* HyperBass: more bass, plus its harmonics for speakers too small for it */
static coef_t c_bass, c_harm_hp, c_harm_lp;
static state_t z_bass, z_harm_hp, z_harm_lp;

/* Fidelity: harmonics of the top octaves, which lossy coding takes away */
static coef_t c_top, c_air;
static state_t z_top[2], z_air[2];

/* 3D Surround: wider sides above the bass, with a short echo of them */
static coef_t c_side;
static state_t z_side;
#define SIDE_N 1024
static float s_side[SIDE_N];
static int s_side_at, s_side_len;

/* Ambience: a small room; four combs and two all-passes a side */
#define COMB_N 1800
#define AP_N 620
typedef struct { float *buf; int len, at; float low; } line_t;
static float s_comb_buf[4][COMB_N], s_ap_buf[4][AP_N];
static line_t s_comb[4], s_ap[4];

/* Dynamic Boost: turns quiet passages up and holds the peaks */
static float s_env, s_gain, s_attack, s_release;

static void reset(void)
{
    static const int comb[4] = { 1116, 1277, 1422, 1557 }, ap[4] = { 225, 556, 248, 341 };
    memset(&z_bass, 0, sizeof(z_bass));
    memset(&z_harm_hp, 0, sizeof(z_harm_hp));
    memset(&z_harm_lp, 0, sizeof(z_harm_lp));
    memset(z_top, 0, sizeof(z_top));
    memset(z_air, 0, sizeof(z_air));
    memset(&z_side, 0, sizeof(z_side));
    memset(s_side, 0, sizeof(s_side));
    memset(s_comb_buf, 0, sizeof(s_comb_buf));
    memset(s_ap_buf, 0, sizeof(s_ap_buf));
    for (int i = 0; i < 4; i++) {
        s_comb[i] = (line_t){ s_comb_buf[i], comb[i] * s_rate / 44100, 0, 0 };
        s_ap[i] = (line_t){ s_ap_buf[i], ap[i] * s_rate / 44100, 0, 0 };
    }
    s_env = 0;
    s_gain = 1;
}

void dfx_setup(const dfx_params_t *p, int rate)
{
    bool fresh = rate != s_rate;
    s_rate = rate;
    c_bass = filter(110, rate, false);
    c_harm_hp = filter(90, rate, true);
    c_harm_lp = filter(420, rate, false);
    c_top = filter(3500, rate, true);
    c_air = filter(6000, rate, true);
    c_side = filter(220, rate, true);
    s_side_len = rate * 11 / 1000;
    s_attack = 1 - expf(-1.0f / (0.0005f * rate));
    s_release = 1 - expf(-1.0f / (0.25f * rate));
    for (int i = 0; i < DFX_COUNT; i++) {
        int a = p->on ? p->amount[i] : 0;
        float k = (a < 0 ? 0 : a > 10 ? 10 : a) / 10.0f;
        if (i == DFX_AMBIENCE && k > 0 && s_k[i] == 0) {
            fresh = true;           /* not the tail from when it was last on */
        }
        s_k[i] = k;
    }
    if (fresh) {
        reset();
    }
}

static inline float allpass(line_t *a, float x)
{
    float d = a->buf[a->at], y = d - 0.5f * x;
    a->buf[a->at] = x + 0.5f * y;
    a->at = a->at + 1 < a->len ? a->at + 1 : 0;
    return y;
}

void dfx_process(float *l, float *r, int n)
{
    float k = s_k[DFX_BASS];
    if (k > 0) {
        for (int i = 0; i < n; i++) {
            float b = bq(&c_bass, &z_bass, (l[i] + r[i]) * 0.5f);
            /* rectified: even harmonics, in proportion at any level */
            float h = bq(&c_harm_lp, &z_harm_lp, bq(&c_harm_hp, &z_harm_hp, fabsf(b)));
            float add = k * (1.2f * b + 1.4f * h);
            l[i] += add;
            r[i] += add;
        }
    }
    k = s_k[DFX_FIDELITY];
    if (k > 0) {
        float *ch[2] = { l, r };
        for (int c = 0; c < 2; c++) {
            for (int i = 0; i < n; i++) {
                float t = bq(&c_top, &z_top[c], ch[c][i]);
                float h = bq(&c_air, &z_air[c], fabsf(t));
                ch[c][i] += k * (0.4f * t + 0.8f * h);
            }
        }
    }
    k = s_k[DFX_SURROUND];
    if (k > 0) {
        for (int i = 0; i < n; i++) {
            float m = (l[i] + r[i]) * 0.5f, s = (l[i] - r[i]) * 0.5f;
            float w = bq(&c_side, &z_side, s);
            int back = s_side_at - s_side_len;
            float echo = s_side[back < 0 ? back + SIDE_N : back];
            s_side[s_side_at] = w;
            s_side_at = (s_side_at + 1) & (SIDE_N - 1);
            s += k * (1.1f * w + 0.35f * echo);
            l[i] = m + s;
            r[i] = m - s;
        }
    }
    k = s_k[DFX_AMBIENCE];
    if (k > 0) {
        for (int i = 0; i < n; i++) {
            float x = (l[i] + r[i]) * 0.06f, wet = 0;
            for (int c = 0; c < 4; c++) {
                line_t *q = &s_comb[c];
                float d = q->buf[q->at];
                q->low = d * 0.7f + q->low * 0.3f;      /* the highs die first */
                q->buf[q->at] = x + q->low * 0.76f;
                q->at = q->at + 1 < q->len ? q->at + 1 : 0;
                wet += d;
            }
            l[i] += k * 1.6f * allpass(&s_ap[1], allpass(&s_ap[0], wet));
            r[i] += k * 1.6f * allpass(&s_ap[3], allpass(&s_ap[2], wet));
        }
    }
    /* always, so that the others do not overload */
    float boost = powf(10.0f, s_k[DFX_BOOST] * 9.0f / 20.0f);
    for (int i = 0; i < n; i++) {
        float a = fabsf(l[i]), b = fabsf(r[i]);
        a = a > b ? a : b;
        s_env += (a - s_env) * (a > s_env ? s_attack : s_release);
        float want = s_env * boost > 0.84f ? 0.84f / s_env : boost;
        /* down at once, up slowly: no clicks when it lets go */
        s_gain += (want - s_gain) * (want < s_gain ? s_attack : s_release);
        l[i] *= s_gain;
        r[i] *= s_gain;
    }
}
