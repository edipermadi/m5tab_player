/* Finds the 16-bit stereo output of a USB Audio Class 2.0 device in its
 * configuration descriptor. */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t control_iface, iface, alt, ep;
    uint8_t clock;              /* clock source */
    uint8_t unit;               /* feature unit (volume, mute), 0 = none */
    uint8_t volume, mute;       /* channels it can set, a bit each: 0 = all, 1 = left, 2 = right */
    uint16_t packet;            /* most bytes in one */
} uac2_out_t;

typedef enum {
    UAC2_OK,
    UAC2_NOT,                   /* not a 2.0 output */
    UAC2_NO_FORMAT,             /* no 16-bit stereo */
    UAC2_OWN_CLOCK,             /* needs rate feedback, which uac2.c does not do */
} uac2_result_t;

uac2_result_t uac2_parse(uac2_out_t *out, const uint8_t *config, size_t len, int iface);
