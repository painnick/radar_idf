idf_component_register(
    SRCS "main.c" "motor_tb6612fng.c" "hall_sensor.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_app_format driver freertos esp_timer
)
