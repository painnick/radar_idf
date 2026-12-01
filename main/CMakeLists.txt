idf_component_register(
    SRCS "main.c" "motor_drv8871.c" "hall_sensor.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_app_format driver freertos esp_timer
)
