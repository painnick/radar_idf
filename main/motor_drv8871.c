#include "motor_drv8871.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"

static const char *TAG = "drv8871";

#define MOTOR_PWM_RES_BITS LEDC_TIMER_10_BIT
#define MOTOR_PWM_DUTY_MAX ((1U << 10) - 1U)
#define MOTOR_LEDC_MODE    LEDC_LOW_SPEED_MODE
#define MOTOR_LEDC_TIMER   LEDC_TIMER_0
#define MOTOR_LEDC_CH_PWM  LEDC_CHANNEL_0

static int s_in1 = -1;
static int s_in2 = -1;
static int s_legacy_pwma = -1;
static int s_legacy_stby = -1;
static int s_pwm_gpio = -1; /* GPIO currently owned by LEDC, or -1 */
static motor_dir_t s_dir = MOTOR_DIR_STOP;
static uint8_t s_speed_percent = 75;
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
    return ledc_update_duty(MOTOR_LEDC_MODE, MOTOR_LEDC_CH_PWM);
}

/** Detach LEDC from s_pwm_gpio and leave that pin as GPIO output at idle_level. */
static esp_err_t release_pwm_to_gpio(int idle_level)
{
    if (s_pwm_gpio < 0) {
        return ESP_OK;
    }

    int pin = s_pwm_gpio;
    ESP_RETURN_ON_ERROR(ledc_stop(MOTOR_LEDC_MODE, MOTOR_LEDC_CH_PWM, idle_level ? 1 : 0), TAG,
                        "ledc_stop");
    ESP_RETURN_ON_ERROR(gpio_reset_pin(pin), TAG, "gpio_reset_pin PWM");
    ESP_RETURN_ON_ERROR(gpio_set_direction(pin, GPIO_MODE_OUTPUT), TAG, "PWM pin direction");
    ESP_RETURN_ON_ERROR(gpio_set_level(pin, idle_level ? 1 : 0), TAG, "PWM pin level");
    s_pwm_gpio = -1;
    return ESP_OK;
}

static esp_err_t gpio_force_level(int gpio_num, int level)
{
    if (s_pwm_gpio == gpio_num) {
        return release_pwm_to_gpio(level);
    }
    ESP_RETURN_ON_ERROR(gpio_set_direction(gpio_num, GPIO_MODE_OUTPUT), TAG, "gpio direction");
    return gpio_set_level(gpio_num, level ? 1 : 0);
}

/**
 * Drive PWM on gpio_num at duty. Other IN pin is held at other_level (0 or 1).
 * Rebinds LEDC only when the PWM pin changes; same pin → duty update only.
 */
static esp_err_t apply_pwm_drive(int pwm_gpio, int other_gpio, int other_level, uint32_t duty)
{
    ESP_RETURN_ON_ERROR(gpio_force_level(other_gpio, other_level), TAG, "other pin level");

    if (s_pwm_gpio == pwm_gpio) {
        return ledc_apply_duty(duty);
    }

    if (s_pwm_gpio >= 0) {
        ESP_RETURN_ON_ERROR(release_pwm_to_gpio(0), TAG, "release previous PWM pin");
    }

    /* Ensure target pin is free of GPIO reservation before LEDC claims it. */
    ESP_RETURN_ON_ERROR(gpio_reset_pin(pwm_gpio), TAG, "gpio_reset before LEDC");

    ledc_channel_config_t ch = {
        .gpio_num = pwm_gpio,
        .speed_mode = MOTOR_LEDC_MODE,
        .channel = MOTOR_LEDC_CH_PWM,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = MOTOR_LEDC_TIMER,
        .duty = duty,
        .hpoint = 0,
        .flags.output_invert = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ch), TAG, "ledc_channel_config");
    s_pwm_gpio = pwm_gpio;
    return ESP_OK;
}

/**
 * DRV8871 Table 1 (IN1 / IN2):
 *   Forward  IN1=PWM, IN2=0
 *   Reverse  IN1=0,   IN2=PWM
 *   Brake    IN1=1,   IN2=1
 *   Coast    IN1=0,   IN2=0
 */
static esp_err_t apply_coast(void)
{
    ESP_RETURN_ON_ERROR(gpio_force_level(s_in1, 0), TAG, "IN1 coast");
    return gpio_force_level(s_in2, 0);
}

static esp_err_t apply_brake(void)
{
    ESP_RETURN_ON_ERROR(gpio_force_level(s_in1, 1), TAG, "IN1 brake");
    return gpio_force_level(s_in2, 1);
}

static esp_err_t apply_forward(uint8_t speed_percent)
{
    return apply_pwm_drive(s_in1, s_in2, 0, duty_from_percent(speed_percent));
}

static esp_err_t apply_reverse(uint8_t speed_percent)
{
    return apply_pwm_drive(s_in2, s_in1, 0, duty_from_percent(speed_percent));
}

static esp_err_t configure_legacy_pins(int legacy_pwma, int legacy_stby)
{
    uint64_t mask = 0;
    if (legacy_pwma >= 0) {
        mask |= (1ULL << legacy_pwma);
    }
    if (legacy_stby >= 0) {
        mask |= (1ULL << legacy_stby);
    }
    if (mask == 0) {
        return ESP_OK;
    }

    gpio_config_t leg = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&leg), TAG, "legacy gpio_config");

    if (legacy_pwma >= 0) {
        ESP_RETURN_ON_ERROR(gpio_set_level(legacy_pwma, 0), TAG, "PWMA hold LOW");
    }
    if (legacy_stby >= 0) {
        ESP_RETURN_ON_ERROR(gpio_set_level(legacy_stby, 0), TAG, "STBY init LOW");
    }
    return ESP_OK;
}

static esp_err_t wake_from_sleep(void)
{
    ESP_RETURN_ON_ERROR(gpio_force_level(s_in1, 1), TAG, "wake IN1");
    ESP_RETURN_ON_ERROR(gpio_force_level(s_in2, 1), TAG, "wake IN2");
    esp_rom_delay_us(100);
    return apply_coast();
}

esp_err_t motor_drv8871_init(int in1_gpio, int in2_gpio, int legacy_pwma_gpio,
                             int legacy_stby_gpio, uint32_t pwm_freq_hz, uint8_t duty_percent)
{
    ESP_RETURN_ON_FALSE(in1_gpio >= 0 && in2_gpio >= 0, ESP_ERR_INVALID_ARG, TAG,
                        "IN1 and IN2 GPIOs required");
    ESP_RETURN_ON_FALSE(in1_gpio != in2_gpio, ESP_ERR_INVALID_ARG, TAG, "IN1 != IN2");
    if (legacy_pwma_gpio >= 0) {
        ESP_RETURN_ON_FALSE(legacy_pwma_gpio != in1_gpio && legacy_pwma_gpio != in2_gpio,
                            ESP_ERR_INVALID_ARG, TAG, "PWMA clashes with IN1/IN2");
    }
    ESP_RETURN_ON_FALSE(pwm_freq_hz >= 1000 && pwm_freq_hz <= 40000, ESP_ERR_INVALID_ARG, TAG,
                        "PWM freq out of range");
    ESP_RETURN_ON_FALSE(duty_percent >= 1 && duty_percent <= 100, ESP_ERR_INVALID_ARG, TAG,
                        "duty percent 1-100");

    s_in1 = in1_gpio;
    s_in2 = in2_gpio;
    s_legacy_pwma = legacy_pwma_gpio;
    s_legacy_stby = legacy_stby_gpio;
    s_pwm_gpio = -1;
    s_dir = MOTOR_DIR_STOP;
    s_speed_percent = duty_percent;
    s_ready = false;

    ledc_timer_config_t timer = {
        .speed_mode = MOTOR_LEDC_MODE,
        .duty_resolution = MOTOR_PWM_RES_BITS,
        .timer_num = MOTOR_LEDC_TIMER,
        .freq_hz = pwm_freq_hz,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "ledc_timer_config failed");

    gpio_config_t in_io = {
        .pin_bit_mask = (1ULL << s_in1) | (1ULL << s_in2),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&in_io), TAG, "IN1/IN2 gpio_config");
    ESP_RETURN_ON_ERROR(gpio_set_level(s_in1, 0), TAG, "IN1 init LOW");
    ESP_RETURN_ON_ERROR(gpio_set_level(s_in2, 0), TAG, "IN2 init LOW");

    ESP_RETURN_ON_ERROR(configure_legacy_pins(s_legacy_pwma, s_legacy_stby), TAG, "legacy pins");

    s_ready = true;
    ESP_LOGI(TAG, "init IN1=%d IN2=%d PWMA_hold=%d STBY=%d freq=%luHz cruise=%u%%", s_in1, s_in2,
             s_legacy_pwma, s_legacy_stby, (unsigned long)pwm_freq_hz, (unsigned)s_speed_percent);
    return ESP_OK;
}

esp_err_t motor_drv8871_enable(bool enable)
{
    ESP_RETURN_ON_FALSE(s_ready, ESP_ERR_INVALID_STATE, TAG, "not init");

    if (enable) {
        if (s_legacy_stby >= 0) {
            ESP_RETURN_ON_ERROR(gpio_set_level(s_legacy_stby, 1), TAG, "STBY HIGH");
        }
        ESP_RETURN_ON_ERROR(wake_from_sleep(), TAG, "wake");
        if (s_legacy_pwma >= 0) {
            ESP_RETURN_ON_ERROR(gpio_set_level(s_legacy_pwma, 0), TAG, "PWMA hold LOW");
        }
        ESP_LOGI(TAG, "enabled");
    } else {
        if (s_legacy_stby >= 0) {
            ESP_RETURN_ON_ERROR(gpio_set_level(s_legacy_stby, 0), TAG, "STBY LOW");
        }
        ESP_RETURN_ON_ERROR(apply_coast(), TAG, "coast");
        s_dir = MOTOR_DIR_STOP;
        ESP_LOGI(TAG, "disabled (coast)");
    }
    return ESP_OK;
}

esp_err_t motor_drv8871_set_dir(motor_dir_t dir)
{
    ESP_RETURN_ON_FALSE(s_ready, ESP_ERR_INVALID_STATE, TAG, "not init");

    esp_err_t err;
    switch (dir) {
    case MOTOR_DIR_FORWARD:
        err = apply_forward(s_speed_percent);
        break;
    case MOTOR_DIR_REVERSE:
        err = apply_reverse(s_speed_percent);
        break;
    case MOTOR_DIR_BRAKE:
        err = apply_brake();
        break;
    case MOTOR_DIR_STOP:
    default:
        err = apply_coast();
        dir = MOTOR_DIR_STOP;
        break;
    }

    ESP_RETURN_ON_ERROR(err, TAG, "apply outputs");
    s_dir = dir;

    ESP_LOGD(TAG, "dir=%d speed=%u%% pwm_gpio=%d", (int)dir, (unsigned)s_speed_percent, s_pwm_gpio);
    return ESP_OK;
}

esp_err_t motor_drv8871_set_duty_percent(uint8_t duty_percent)
{
    ESP_RETURN_ON_FALSE(duty_percent <= 100, ESP_ERR_INVALID_ARG, TAG, "duty 0-100");
    s_speed_percent = duty_percent;

    /* Same direction: only update LEDC duty — do not rebind GPIO. */
    if (s_ready && s_pwm_gpio >= 0 &&
        (s_dir == MOTOR_DIR_FORWARD || s_dir == MOTOR_DIR_REVERSE)) {
        return ledc_apply_duty(duty_from_percent(duty_percent));
    }
    return ESP_OK;
}

uint8_t motor_drv8871_get_duty_percent(void)
{
    return s_speed_percent;
}

motor_dir_t motor_drv8871_get_dir(void)
{
    return s_dir;
}
