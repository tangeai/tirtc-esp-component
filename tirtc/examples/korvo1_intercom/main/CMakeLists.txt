idf_component_register(SRCS "main.c" "voice.c" "g711.c" "korvo1_audio.c" "network.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_i2s esp_event esp_netif
                                     esp_wifi nvs_flash)
