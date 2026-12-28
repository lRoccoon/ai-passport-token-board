idf_component_register(SRCS "main.c" "ble.c" "console.c" "board.c" "display.c" "font.c" "ui.c" "gesture.c" "prefs.c"
    INCLUDE_DIRS "." REQUIRES bt nvs_flash dash_proto esp_lcd esp_adc esp_driver_gpio esp_driver_i2c
    esp_driver_spi esp_driver_ledc esp_driver_usb_serial_jtag esp_timer)
