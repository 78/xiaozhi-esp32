idf_component_register(SRCS "main.c" "anduril.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_lcd esp_driver_spi esp_driver_ledc esp_timer
                       EMBED_FILES "anduril.bin")
