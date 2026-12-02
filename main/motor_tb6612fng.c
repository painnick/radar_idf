#include "motor_tb6612fng.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "tb6612fng";

/* 10-bit resolution: duty 0..1023 */
#define MOTOR_PWM_RES_BITS LEDC_TIMER_10_BIT
#define MOTOR_PWM_DUTY_MAX ((1U << 10) - 1U)
#define MOTOR_LEDC_MODE    LEDC_LOW_SPEED_MODE
#define MOTOR_LEDC_TIMER   LEDC_TIMER_0
#define MOTOR_LEDC_CH_PWM  LEDC_CHANNEL_0

static int s_pwm = -1;
static int s_ain1 = -1;
static int s_ain2 = -1;
static int s_stby = -1;
static motor_dir_t s_dir = MOTOR_DIR_STOP;
static uint8_t s_duty_percent = 75;
static uint32_t s_run_duty = 0;
static bool s_ready = false;

static uint32_t duty_from_percent(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    return ((uint32_t)percent * MOTOR_PWM_DUTY_MAX + 50U) / 100U;
}

static esp_err_t ledc_apply_duty(uint32_t duty)
{
    ESP_RETURN_ON_ERROR(ledc_set_duty(MOTOR_LEDC_MODE, MOTOR_LEDC_CH_PWM, duty), TAG,
                        "ledc_set_duty");
    ESP_RETURN_ON_ERROR(ledc_update_duty(MOTOR_LEDC_MODE, MOTOR_LEDC_CH_PWM), TAG,
                        "ledc_update_duty");
    return ESP_OK;
}

/**
 * TB6612FNG truth table (one channel, STBY=HIGH):
 *   AIN1 AIN2 PWM  | result
 *   1    0    PWM  | CW  (forward)
 *   0    1    PWM  | CCW (reverse)
 *   1    1    x    | short brake
 *   0    0    x    | stop (coast / high-Z)
 */
static esp_err_t apply_outputs(int ain1_level, int ain2_level, uint32_t pwm_duty)
{
    ESP_RETURN_ON_ERROR(gpio_set_level(s_ain1, ain1_level ? 1 : 0), TAG, "AIN1 set failed");
    ESP_RETURN_ON_ERROR(gpio_set_level(s_ain2, ain2_level ? 1 : 0), TAG, "AIN2 set failed");
    ESP_RETURN_ON_ERROR(ledc_apply_duty(pwm_duty), TAG, "PWM duty failed");
    return ESP_OK;
}

esp_err_t motor_tb6612fng_init(int pwm_gpio, int ain1_gpio, int ain2_gpio, int stby_gpio,
                               uint32_t pwm_freq_hz, uint8_t duty_percent)
{
    ESP_RETURN_ON_FALSE(pwm_gpio >= 0 && ain1_gpio >= 0 && ain2_gpio >= 0, ESP_ERR_INVALID_ARG,
                        TAG, "PWM/AIN1/AIN2 GPIOs required");
    ESP_RETURN_ON_FALSE(pwm_freq_hz >= 1000 && pwm_freq_hz <= 40000, ESP_ERR_INVALID_ARG, TAG,
                        "PWM freq out of range");
    ESP_RETURN_ON_FALSE(duty_percent >= 1 && duty_percent <= 100, ESP_ERR_INVALID_ARG, TAG,
                        "duty percent 1-100");

    s_pwm = pwm_gpio;
    s_ain1 = ain1_gpio;
    s_ain2 = ain2_gpio;
    s_stby = stby_gpio;
    s_dir = MOTOR_DIR_STOP;
    s_duty_percent = duty_percent;
    s_run_duty = duty_from_percent(duty_percent);
    s_ready = false;

    uint64_t dir_mask = (1ULL << s_ain1) | (1ULL << s_ain2);
    if (s_stby >= 0) {
        dir_mask |= (1ULL << s_stby);
    }

    gpio_config_t dir_io = {
        .pin_bit_mask = dir_mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&dir_io), TAG, "gpio_config dir/STBY failed");

    /* Safe idle: STBY low (if controlled), AIN1/AIN2 low, PWM 0 */
    if (s_stby >= 0) {
        ESP_RETURN_ON_ERROR(gpio_set_level(s_stby, 0), TAG, "STBY low failed");
    }
    ESP_RETURN_ON_ERROR(gpio_set_level(s_ain1, 0), TAG, "AIN1 low failed");
    ESP_RETURN_ON_ERROR(gpio_set_level(s_ain2, 0), TAG, "AIN2 low failed");

    ledc_timer_config_t timer = {
        .speed_mode = MOTOR_LEDC_MODE,
        .duty_resolution = MOTOR_PWM_RES_BITS,
        .timer_num = MOTOR_LEDC_TIMER,
        .freq_hz = pwm_freq_hz,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "ledc_timer_config failed");

    ledc_channel_config_t ch_pwm = {
        .gpio_num = s_pwm,
        .speed_mode = MOTOR_LEDC_MODE,
        .channel = MOTOR_LEDC_CH_PWM,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = MOTOR_LEDC_TIMER,
        .duty = 0,
        .hpoint = 0,
        .flags.output_invert = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ch_pwm), TAG, "LEDC PWM channel failed");

    s_ready = true;
    ESP_LOGI(TAG, "init PWM=%d AIN1=%d AIN2=%d STBY=%d PWM=%luHz duty=%u%%", s_pwm, s_ain1,
             s_ain2, s_stby, (unsigned long)pwm_freq_hz, (unsigned)s_duty_percent);
    return ESP_OK;
}

esp_err_t motor_tb6612fng_enable(bool enable)
{
    if (s_stby < 0) {
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(gpio_set_level(s_stby, enable ? 1 : 0), TAG, "STBY set failed");
    if (!enable) {
        s_dir = MOTOR_DIR_STOP;
        if (s_ready) {
            apply_outputs(0, 0, 0);
        }
    }
    ESP_LOGI(TAG, "STBY %s", enable ? "HIGH (run)" : "LOW (standby)");
    return ESP_OK;
}

esp_err_t motor_tb6612fng_set_dir(motor_dir_t dir)
{
    ESP_RETURN_ON_FALSE(s_ready, ESP_ERR_INVALID_STATE, TAG, "not init");

    int ain1 = 0;
    int ain2 = 0;
    uint32_t pwm = 0;

    switch (dir) {
    case MOTOR_DIR_FORWARD:
        ain1 = 1;
        ain2 = 0;
        pwm = s_run_duty;
        break;
    case MOTOR_DIR_REVERSE:
        ain1 = 0;
        ain2 = 1;
        pwm = s_run_duty;
        break;
    case MOTOR_DIR_BRAKE:
        ain1 = 1;
        ain2 = 1;
        pwm = MOTOR_PWM_DUTY_MAX; /* datasheet short-brake with PWM high */
        break;
    case MOTOR_DIR_STOP:
    default:
        ain1 = 0;
        ain2 = 0;
        pwm = 0;
        dir = MOTOR_DIR_STOP;
        break;
    }

    ESP_RETURN_ON_ERROR(apply_outputs(ain1, ain2, pwm), TAG, "apply_outputs failed");
    s_dir = dir;

    ESP_LOGD(TAG, "dir=%d AIN1=%d AIN2=%d PWM_duty=%lu (run=%u%%)", (int)dir, ain1, ain2,
             (unsigned long)pwm, (unsigned)s_duty_percent);
    return ESP_OK;
}

esp_err_t motor_tb6612fng_set_duty_percent(uint8_t duty_percent)
{
    ESP_RETURN_ON_FALSE(duty_percent <= 100, ESP_ERR_INVALID_ARG, TAG, "duty percent 0-100");
    s_duty_percent = duty_percent;
    s_run_duty = duty_from_percent(duty_percent);

    /* Re-apply current run direction so speed changes immediately (0% = outputs off). */
    if (s_ready && (s_dir == MOTOR_DIR_FORWARD || s_dir == MOTOR_DIR_REVERSE)) {
        return motor_tb6612fng_set_dir(s_dir);
    }
    return ESP_OK;
}

uint8_t motor_tb6612fng_get_duty_percent(void)
{
    return s_duty_percent;
}

motor_dir_t motor_tb6612fng_get_dir(void)
{
    return s_dir;
}
