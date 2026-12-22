/* 10-band equalizer, enhancer (dfx.h), balance, and the sample tap behind the visualizer. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "dfx.h"

#define EQ_BANDS 10
#define EQ_MAX_DB 12

extern const int eq_freq[EQ_BANDS];

typedef struct {
    bool on;
    int8_t preamp;              /* dB */
    int8_t band[EQ_BANDS];      /* dB */
    int8_t balance;             /* -100 (left) .. 100 (right) */
} dsp_params_t;

void dsp_set(const dsp_params_t *p);                    /* any thread */
void dsp_set_dfx(const dfx_params_t *p);                /* any thread */
void dsp_process(int16_t *stereo, int frames, int rate);/* audio thread; also feeds the tap */
void dsp_tap_clear(void);
/* gain of the current curve at a frequency, dB (for the EQ graph) */
float dsp_curve_db(const dsp_params_t *p, float hz);

#define SPEC_N 1024
/* the last SPEC_N mono samples heard, latency frames behind the newest */
void dsp_tap_read(float out[SPEC_N], int latency);
/* bars 0..1, log-spaced 50 Hz .. 16 kHz */
void dsp_spectrum(const float in[SPEC_N], int rate, float *bars, int nbars);
