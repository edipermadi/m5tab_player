/* Volume keys of a USB headset or keyboard, from its HID reports. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HID_KEYS_FIELDS 4

typedef struct {
    bool ids;                   /* reports start with their number */
    int n;
    struct {
        uint8_t id;
        bool array;             /* holds the codes of the keys down; else a bit for each key */
        uint8_t size;           /* bits */
        int count, bit;         /* array: entries, and where they start */
        int32_t base;           /* array: code = value + base */
        int up_bit, down_bit;   /* bits, or -1 */
        bool up, down;          /* as last reported */
    } f[HID_KEYS_FIELDS];
} hid_keys_t;

/* From a report descriptor. False if it has no volume keys. */
bool hid_keys_parse(hid_keys_t *k, const uint8_t *desc, size_t len);
/* +1 volume up pressed, -1 volume down, 0 neither */
int hid_keys_read(hid_keys_t *k, const uint8_t *report, size_t len);
