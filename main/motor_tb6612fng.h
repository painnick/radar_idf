#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MOTOR_DIR_STOP = 0,
    MOTOR_DIR_FORWARD, /* toward end B: AIN1=1, AIN2=0, PWM=duty */
    MOTOR_DIR_REVERSE, /* toward end A: AIN1=0, AIN2=1, PWM=duty */
    MOTOR_DIR_BRAKE,   /* AIN1=1, AIN2=1 (short brake) */
} motor_dir_t;

/**
 * @brief Initialize TB6612FNG channel A (or B) with LEDC PWM on PWMx.
 *
 * Control pins (one H-bridge channel):
 *   - pwm_gpio  : PWMA / PWMB (LEDC PWM speed)
 *   - ain1_gpio : AIN1 / BIN1 (direction)
 *   - ain2_gpio : AIN2 / BIN2 (direction)
 *   - stby_gpio : STBY, or -1 if hardwired HIGH
 *
 * @param pwm_freq_hz   PWM frequency (e.g. 20000)
 * @param duty_percent  Cruise duty cycle 1–100 (e.g. 80)
 */
esp_err_t motor_tb6612fng_init(int pwm_gpio, int ain1_gpio, int ain2_gpio, int stby_gpio,
                               uint32_t pwm_freq_hz, uint8_t duty_percent);

/** Enable driver (STBY high). No-op if STBY hardwired. */
esp_err_t motor_tb6612fng_enable(bool enable);

/** Set direction / coast / brake using configured PWM duty. */
esp_err_t motor_tb6612fng_set_dir(motor_dir_t dir);

/** Change run speed (0–100 %). 0 stops PWM while keeping direction state. Re-applies if running. */
esp_err_t motor_tb6612fng_set_duty_percent(uint8_t duty_percent);

uint8_t motor_tb6612fng_get_duty_percent(void);

motor_dir_t motor_tb6612fng_get_dir(void);

#ifdef __cplusplus
}
#endif
