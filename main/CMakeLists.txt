idf_component_register(
    SRCS
        "main.c"
        "core/bio.c" "core/text.c" "core/decoder.c" "core/dsp.c" "core/dfx.c" "core/resample.c" "core/hid_keys.c" "core/uac2_desc.c" "core/playlist.c" "core/player.c"
        "ui/ui.c" "ui/font_text.c" "ui/font_small.c"
        "port/plat_tab5.c" "port/lvgl_tab5.c" "port/serial_cmd.c" "port/storage.c" "port/power.c" "port/usb_audio.c" "port/uac2.c"
        "bsp/bsp_power.c" "bsp/bsp_touch.c" "bsp/bsp_display_tab5.c" "bsp/bsp_backlight.c"
        "bsp/bsp_audio.c" "bsp/bsp_codec_es8388.c"
    INCLUDE_DIRS "."
    REQUIRES
        esp_lcd esp_driver_i2c esp_driver_i2s esp_driver_ledc esp_driver_gpio esp_driver_sdmmc
        esp_driver_usb_serial_jtag sdmmc fatfs vfs nvs_flash esp_timer esp_pm esp_psram esp_hw_support
        esp_ringbuf esp_rom pthread minimp3 opusfile lvgl__lvgl espressif__usb_host_uac espressif__usb_host_hid espressif__usb
)
