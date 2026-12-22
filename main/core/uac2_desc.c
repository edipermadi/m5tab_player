#include "uac2_desc.h"
#include <stdbool.h>
#include <string.h>

enum { D_INTERFACE = 4, D_ENDPOINT = 5, D_CS_INTERFACE = 0x24 };
enum { AC_INPUT = 2, AC_OUTPUT = 3, AC_FEATURE = 6, AC_CLOCK = 10, AC_CLOCK_SELECTOR = 11, AC_CLOCK_MULTIPLIER = 12 };
#define PROTOCOL_2 0x20

/* the next descriptor from *at, whole and within len, or NULL */
static const uint8_t *next(const uint8_t *c, size_t len, size_t *at)
{
    if (*at + 2 > len || c[*at] < 2 || *at + c[*at] > len) {
        return NULL;
    }
    const uint8_t *d = c + *at;
    *at += d[0];
    return d;
}

static bool is_audio2(const uint8_t *d, int subclass)
{
    return d[0] >= 9 && d[5] == 1 && d[6] == subclass && d[7] == PROTOCOL_2;
}

/* a unit, terminal or clock of the audio control interface: by id, or with
   id < 0 the nth of its type */
static const uint8_t *entity(const uint8_t *c, size_t len, int id, int type, int nth, int *control)
{
    const uint8_t *d;
    bool in = false;
    for (size_t at = 0; (d = next(c, len, &at));) {
        if (d[1] == D_INTERFACE) {
            in = is_audio2(d, 1);
            if (in && control) {
                *control = d[2];
            }
        } else if (in && d[1] == D_CS_INTERFACE && d[0] >= 5 && d[2] >= AC_INPUT &&
                   (id >= 0 ? d[3] == id : d[2] == type && nth-- == 0)) {
            return d;
        }
    }
    return NULL;
}

static uint8_t find_clock(const uint8_t *c, size_t len, int id)
{
    for (int hops = 0; hops < 4; hops++) {
        const uint8_t *d = entity(c, len, id, 0, 0, NULL);
        if (!d) {
            return 0;
        }
        if (d[2] == AC_CLOCK) {
            return id;
        }
        if (d[2] == AC_CLOCK_SELECTOR && d[0] >= 6) {
            id = d[5];
        } else if (d[2] == AC_CLOCK_MULTIPLIER) {
            id = d[4];
        } else {
            return 0;
        }
    }
    return 0;
}

/* the volume right before the earphones, not that of the microphone or of
   the microphone's sidetone */
static void find_volume(uac2_out_t *o, const uint8_t *c, size_t len)
{
    const uint8_t *t;
    for (int n = 0; (t = entity(c, len, -1, AC_OUTPUT, n, NULL)); n++) {
        if (t[0] < 9 || t[5] == 1) {        /* 0x01xx: towards the USB */
            continue;
        }
        const uint8_t *u = entity(c, len, t[7], 0, 0, NULL);
        if (!u || u[2] != AC_FEATURE || u[0] < 10) {
            continue;
        }
        o->unit = u[3];
        for (int ch = 0; ch < 3 && 5 + 4 * ch + 4 < u[0]; ch++) {
            o->mute |= ((u[5 + 4 * ch] & 3) == 3) << ch;
            o->volume |= ((u[5 + 4 * ch] >> 2 & 3) == 3) << ch;
        }
        return;
    }
}

uac2_result_t uac2_parse(uac2_out_t *o, const uint8_t *c, size_t len, int iface)
{
    uac2_result_t result = UAC2_NOT;
    const uint8_t *d;
    bool in = false, stereo = false, bits16 = false;
    int alt = 0, terminal = 0, control = -1;

    memset(o, 0, sizeof(*o));
    for (size_t at = 0; (d = next(c, len, &at));) {
        if (d[1] == D_INTERFACE) {
            in = is_audio2(d, 2) && d[2] == iface;
            alt = in ? d[3] : 0;
            stereo = bits16 = false;
            if (in && result == UAC2_NOT) {
                result = UAC2_NO_FORMAT;
            }
        } else if (in && d[1] == D_CS_INTERFACE && d[0] >= 11 && d[2] == 1) {
            terminal = d[3];
            stereo = d[5] == 1 && (d[6] & 1) && d[10] == 2;
        } else if (in && d[1] == D_CS_INTERFACE && d[0] >= 6 && d[2] == 2) {
            bits16 = d[3] == 1 && d[4] == 2 && d[5] == 16;
        } else if (in && d[1] == D_ENDPOINT && d[0] >= 7 && stereo && bits16 && !(d[2] & 0x80) && (d[3] & 3) == 1) {
            if ((d[3] >> 2 & 3) == 1) {
                result = UAC2_OWN_CLOCK;
                continue;
            }
            const uint8_t *t = entity(c, len, terminal, 0, 0, &control);
            if (!t || t[2] != AC_INPUT || t[0] < 8 || d[6] != 1) {
                continue;
            }
            o->control_iface = control;
            o->iface = iface;
            o->alt = alt;
            o->ep = d[2];
            o->packet = (d[4] | d[5] << 8) & 0x7FF;
            o->clock = find_clock(c, len, t[7]);
            find_volume(o, c, len);
            return UAC2_OK;
        }
    }
    return result;
}
