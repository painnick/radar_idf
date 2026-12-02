#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
  MOTOR_DIR_STOP = 0,
  MOTOR_DIR_FORWARD, /* IN1=PWM, IN2=0 */
  MOTOR_DIR_REVERSE, /* IN1=0, IN2=PWM */
  MOTOR_DIR_BRAKE,   /* IN1=1, IN2=1 */
} MotorDir;

void motor_drv8871_init(uint32_t pwm_freq_hz, uint8_t cruise_percent);
void motor_drv8871_enable(bool enable);
void motor_drv8871_set_dir(MotorDir dir);
void motor_drv8871_set_duty_percent(uint8_t duty_percent);
uint8_t motor_drv8871_get_duty_percent(void);
MotorDir motor_drv8871_get_dir(void);
void motor_drv8871_log_outputs(const char *tag);
