idf_component_register(
    SRCS "main.c" "board.c" "wifi.c" "portal.c" "core.c" "player.c" "ui.c" "history.c" "cover.c" "picture.c"
         "fonts/font_text_14.c" "fonts/font_text_18.c" "fonts/font_text_22.c"
         "fonts/font_text_28.c" "fonts/font_text_36.c" "fonts/font_text_64.c" "fonts/font_text_96.c"
    INCLUDE_DIRS "."
    REQUIRES esp_lcd esp_driver_spi esp_driver_i2c esp_driver_gpio esp_driver_ledc
             esp_wifi esp_netif esp_event nvs_flash esp_timer esp_pm esp_http_client esp-tls mbedtls esp_http_server json lwip
             esp_lcd_jd9853)
