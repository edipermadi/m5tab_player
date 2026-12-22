#include "hid_keys.h"
#include <string.h>

#define PAGE_CONSUMER 0x0C
#define VOLUME_UP     (PAGE_CONSUMER << 16 | 0xE9)
#define VOLUME_DOWN   (PAGE_CONSUMER << 16 | 0xEA)

bool hid_keys_parse(hid_keys_t *k, const uint8_t *desc, size_t len)
{
    static const uint8_t bytes[] = { 0, 1, 2, 4 };
    uint32_t page = 0, usage[16], from = 0, to = 0;
    int32_t logical_min = 0;
    int size = 0, count = 0, id = 0, usages = 0;
    bool range = false;
    int at[256] = { 0 };        /* bits so far, by report */

    memset(k, 0, sizeof(*k));
    for (size_t i = 0; i < len;) {
        uint8_t item = desc[i++];
        if (item == 0xFE) {     /* long item */
            i += i < len ? 2 + desc[i] : 0;
            continue;
        }
        int n = bytes[item & 3];
        if (i + n > len) {
            break;
        }
        uint32_t v = 0;
        for (int b = 0; b < n; b++) {
            v |= (uint32_t)desc[i + b] << (8 * b);
        }
        i += n;
        uint32_t full = n == 4 ? v : page << 16 | v;    /* as a usage */
        switch (item & 0xFC) {
        case 0x04: page = v & 0xFFFF; break;
        case 0x14: logical_min = n == 1 ? (int8_t)v : n == 2 ? (int16_t)v : (int32_t)v; break;
        case 0x74: size = v & 0xFF; break;
        case 0x94: count = v & 0xFFFF; break;
        case 0x84: id = v & 0xFF; k->ids = true; break;
        case 0x08:
            if (usages < 16) {
                usage[usages++] = full;
            }
            break;
        case 0x18: from = full; range = true; break;
        case 0x28: to = full; range = true; break;
        case 0x80: {            /* input */
            bool array = !(v & 2);
            int up = -1, down = -1;
            if (!(v & 1) && array) {
                if (range && from <= VOLUME_UP && to >= VOLUME_DOWN && size >= 8 && size <= 16) {
                    up = down = at[id];
                }
            } else if (!(v & 1) && size == 1) {
                for (int b = 0; b < count; b++) {
                    uint32_t u = range ? from + b : b < usages ? usage[b] : 0;
                    if (u == VOLUME_UP) {
                        up = at[id] + b;
                    } else if (u == VOLUME_DOWN) {
                        down = at[id] + b;
                    }
                }
            }
            if ((up >= 0 || down >= 0) && k->n < HID_KEYS_FIELDS) {
                k->f[k->n].id = id;
                k->f[k->n].array = array;
                k->f[k->n].size = size;
                k->f[k->n].count = count;
                k->f[k->n].bit = at[id];
                k->f[k->n].base = (int32_t)(from & 0xFFFF) - logical_min;
                k->f[k->n].up_bit = up;
                k->f[k->n].down_bit = down;
                k->n++;
            }
            at[id] += size * count;
        }   /* fall through */
        case 0x90: case 0xB0: case 0xA0: case 0xC0:     /* these end the usages */
            usages = 0;
            range = false;
            from = to = 0;
            break;
        }
    }
    return k->n > 0;
}

static uint32_t bits(const uint8_t *p, size_t len, int at, int size)
{
    uint32_t v = 0;
    for (int i = 0; i < size; i++, at++) {
        if (at >= 0 && (size_t)(at / 8) < len) {
            v |= (uint32_t)(p[at / 8] >> (at % 8) & 1) << i;
        }
    }
    return v;
}

int hid_keys_read(hid_keys_t *k, const uint8_t *report, size_t len)
{
    int id = 0, steps = 0;
    if (k->ids) {
        if (!len) {
            return 0;
        }
        id = *report++;
        len--;
    }
    for (int i = 0; i < k->n; i++) {
        if (k->f[i].id != id) {
            continue;
        }
        bool up = false, down = false;
        if (k->f[i].array) {
            for (int e = 0; e < k->f[i].count && (size_t)e < len; e++) {
                int32_t code = (int32_t)bits(report, len, k->f[i].bit + e * k->f[i].size, k->f[i].size) + k->f[i].base;
                up |= code == (VOLUME_UP & 0xFFFF);
                down |= code == (VOLUME_DOWN & 0xFFFF);
            }
        } else {
            up = bits(report, len, k->f[i].up_bit, 1);
            down = bits(report, len, k->f[i].down_bit, 1);
        }
        steps += (up && !k->f[i].up) - (down && !k->f[i].down);
        k->f[i].up = up;
        k->f[i].down = down;
    }
    return steps > 0 ? 1 : steps < 0 ? -1 : 0;
}
