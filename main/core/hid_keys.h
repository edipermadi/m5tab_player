/* Volume, play/pause and track keys of a USB headset or keyboard, from its HID reports. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HID_KEYS_FIELDS 4

enum { HID_KEY_UP = 1, HID_KEY_DOWN = 2, HID_KEY_PLAY = 4, HID_KEY_NEXT = 8, HID_KEY_PREV = 16, HID_KEYS = 5 };

typedef struct {
    bool ids;                   /* reports start with their number */
    int n;
    struct {
        uint8_t id;
        bool array;             /* holds the codes of the keys down; else a bit for each key */
        uint8_t size;           /* bits */
        int count, bit;         /* array: entries, and where they start */
        int32_t base;           /* array: code = value + base */
        int key_bit[HID_KEYS];  /* where each key's bit is, or -1 */
        uint8_t down;           /* HID_KEY_ flags, as last reported */
    } f[HID_KEYS_FIELDS];
} hid_keys_t;

/* From a report descriptor. The HID_KEY_ flags of those it has. */
int hid_keys_parse(hid_keys_t *k, const uint8_t *desc, size_t len);
/* The HID_KEY_ flags of those pressed since the last report */
int hid_keys_read(hid_keys_t *k, const uint8_t *report, size_t len);
