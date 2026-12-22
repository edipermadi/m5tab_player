/* USB Audio Class 2.0 output for simple devices (Apple's USB-C EarPods):
 * full speed, 16-bit stereo at 48 kHz, no clock of their own. One at a time.
 * Everything but uac2_write is for one task, and waits for the bus. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#define UAC2_RATE 48000

/* After usb_host_install. gone() comes from the driver's task. */
esp_err_t uac2_install(int priority, int core, void (*gone)(void));
/* ESP_ERR_NOT_FOUND: not a 2.0 device, try the 1.0 driver. ESP_ERR_NOT_SUPPORTED: one we cannot use. */
esp_err_t uac2_open(uint8_t addr, uint8_t iface, size_t queue_bytes);
esp_err_t uac2_start(void);
esp_err_t uac2_restart(void);
void uac2_close(void);
/* 1/256 dB. False without a volume control. */
bool uac2_volume_range(int16_t *min, int16_t *max);
esp_err_t uac2_set_volume(int16_t db);
esp_err_t uac2_write(const void *pcm, size_t bytes, TickType_t wait);
