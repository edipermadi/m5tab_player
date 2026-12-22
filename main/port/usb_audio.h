/* A USB sound card (headset dongle, DAC) in the Tab5's USB-A port. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

void usb_audio_start(void);
/* one is plugged in and takes the sound */
bool usb_audio_active(void);
/* 16-bit stereo at rate Hz, converted if the device needs it. Audio thread
   only; blocks until there is room, gives up if the device is gone. */
void usb_audio_write(const int16_t *stereo, int frames, int rate);
/* the queue, in frames at rate Hz */
int usb_audio_latency(int rate);
void usb_audio_volume(int percent);     /* any thread, does not block */
/* volume key presses on the device since the last call: up minus down */
int usb_audio_keys(void);
/* and of play/pause */
int usb_audio_play_key(void);
/* and of the track keys: next minus previous */
int usb_audio_track_keys(void);
