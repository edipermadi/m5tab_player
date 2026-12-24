/* What the player and the UI need from the machine they run on. Implemented by
 * port/ on the Tab5 and by tools/sim/ on a PC. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

uint32_t plat_ms(void);
void plat_sleep_ms(int ms);

typedef enum { THREAD_AUDIO, THREAD_WORKER } thread_kind_t;
bool plat_thread(void (*fn)(void *), void *arg, const char *name, thread_kind_t kind);

/* 16-bit stereo output. write blocks until there is room. */
bool audio_out_set_rate(uint32_t hz);
void audio_out_write(const int16_t *stereo, int frames);
void audio_out_volume(int percent);
/* nothing will be written for a while: the output may power down until the
 * next set_rate or write */
void audio_out_sleep(void);
/* the sound goes to a USB device */
bool audio_out_usb(void);
/* presses of a headset's volume keys since the last call: up minus down */
int plat_volume_keys(void);
/* and of its play/pause key */
int plat_play_key(void);
/* and of its track keys: next minus previous */
int plat_track_keys(void);
/* frames written but not yet heard */
int audio_out_latency(void);

/* 0 = dark: the display may power down, and must be drawn anew afterwards,
 * which this does itself. Call from the LVGL thread. */
void plat_brightness(int percent);
void plat_power_off(void);
/* percent 0..100, or -1 without a battery */
int plat_battery(bool *charging);
/* running on the battery, nothing plugged in */
bool plat_on_battery(void);

bool plat_settings_load(void *blob, size_t len);
void plat_settings_save(const void *blob, size_t len);
