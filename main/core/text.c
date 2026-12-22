#include "text.h"
#include <string.h>
#include <strings.h>

static size_t put(char *out, size_t cap, size_t at, uint32_t c)
{
    uint8_t b[4];
    int n;
    if (c < 0x80) {
        b[0] = c; n = 1;
    } else if (c < 0x800) {
        b[0] = 0xC0 | c >> 6; b[1] = 0x80 | (c & 63); n = 2;
    } else if (c < 0x10000) {
        b[0] = 0xE0 | c >> 12; b[1] = 0x80 | ((c >> 6) & 63); b[2] = 0x80 | (c & 63); n = 3;
    } else {
        b[0] = 0xF0 | c >> 18; b[1] = 0x80 | ((c >> 12) & 63);
        b[2] = 0x80 | ((c >> 6) & 63); b[3] = 0x80 | (c & 63); n = 4;
    }
    if (at + n >= cap) {
        return 0;
    }
    memcpy(out + at, b, n);
    return at + n;
}

void text_copy(char *out, size_t cap, const char *in)
{
    size_t n = strlen(in);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((uint8_t)in[n] & 0xC0) == 0x80) {
            n--;
        }
    }
    memmove(out, in, n);
    out[n] = 0;
}

void text_from_id3(char *out, size_t cap, const uint8_t *in, size_t n, int enc)
{
    size_t at = 0;
    if (enc == 3) {
        while (at < n && at + 1 < cap && in[at]) {
            out[at] = in[at];
            at++;
        }
        while (at && at < n && ((uint8_t)in[at] & 0xC0) == 0x80) {
            at--;                               /* cut inside a character */
        }
    } else if (enc == 1 || enc == 2) {
        bool be = enc == 2;
        size_t i = 0;
        if (n >= 2 && in[0] == 0xFF && in[1] == 0xFE) {
            be = false; i = 2;
        } else if (n >= 2 && in[0] == 0xFE && in[1] == 0xFF) {
            be = true; i = 2;
        }
        while (i + 1 < n) {
            uint32_t c = be ? in[i] << 8 | in[i + 1] : in[i + 1] << 8 | in[i];
            i += 2;
            if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) {
                uint32_t d = be ? in[i] << 8 | in[i + 1] : in[i + 1] << 8 | in[i];
                i += 2;
                c = 0x10000 + ((c - 0xD800) << 10) + ((d - 0xDC00) & 0x3FF);
            }
            size_t k = c ? put(out, cap, at, c) : 0;
            if (!k) {
                break;
            }
            at = k;
        }
    } else {
        for (size_t i = 0; i < n && in[i]; i++) {
            size_t k = put(out, cap, at, in[i]);
            if (!k) {
                break;
            }
            at = k;
        }
    }
    while (at && (out[at - 1] == ' ' || out[at - 1] == '\r' || out[at - 1] == '\n')) {
        at--;
    }
    out[at] = 0;
}

void text_from_path(char *out, size_t cap, const char *path)
{
    const char *s = strrchr(path, '/');
    text_copy(out, cap, s ? s + 1 : path);
    char *dot = strrchr(out, '.');
    if (dot && dot != out) {
        *dot = 0;
    }
}

bool text_has_ext(const char *name, const char *ext)
{
    const char *dot = strrchr(name, '.');
    return dot && strcasecmp(dot + 1, ext) == 0;
}

bool text_is_audio(const char *name)
{
    return text_has_ext(name, "mp3") || text_has_ext(name, "opus") || text_has_ext(name, "ogg");
}
