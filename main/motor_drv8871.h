#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MOTOR_DIR_STOP = 0,
    MOTOR_DIR_FORWARD, /* IN1=PWM, IN2=0 (Table 1 forward) */
    MOTOR_DIR_REVERSE, /* IN1=0, IN2=PWM */
    MOTOR_DIR_BRAKE,   /* IN1=1, IN2=1 */
} motor_dir_t;

/**
 * @brief DRV8871 on TB6612 PCB nets (default GPIO6=IN1, GPIO7=IN2).
 *
 * Table 1:
 *   Forward — IN1=1/PWM, IN2=0
 *   Reverse — IN1=0, IN2=1/PWM
 *   Brake   — IN1=1, IN2=1
 *   Coast   — IN1=0, IN2=0
 */
esp_err_t motor_drv8871_init(int in1_gpio, int in2_gpio, int legacy_pwma_gpio,
                             int legacy_stby_gpio, uint32_t pwm_freq_hz, uint8_t duty_percent);

esp_err_t motor_drv8871_enable(bool enable);

esp_err_t motor_drv8871_set_dir(motor_dir_t dir);

esp_err_t motor_drv8871_set_duty_percent(uint8_t duty_percent);

uint8_t motor_drv8871_get_duty_percent(void);

motor_dir_t motor_drv8871_get_dir(void);

#ifdef __cplusplus
}
#endif