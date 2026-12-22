/* An audio enhancer in the manner of the DFX plug-in for Winamp: five effects,
 * 0..10 each. Own algorithms. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { DFX_FIDELITY, DFX_AMBIENCE, DFX_SURROUND, DFX_BOOST, DFX_BASS, DFX_COUNT } dfx_fx_t;

typedef struct {
    bool on;
    int8_t amount[DFX_COUNT];
} dfx_params_t;

/* audio thread: a block of at most 64 frames, full scale = 1 */
void dfx_setup(const dfx_params_t *p, int rate);    /* on a change of either */
void dfx_process(float *l, float *r, int n);
