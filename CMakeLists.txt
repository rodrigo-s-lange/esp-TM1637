idf_component_register(
    SRCS "esp_tm1637.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_at esp_pins esp_driver_gpio freertos
)
