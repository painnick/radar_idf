/**
 * @file main.c
 * @brief ESP32-C3: TB6612FNG DC motor + 2 Hall end-stops, one reciprocation then stop.
 *
 * Wiring (defaults, change via menuconfig "Radar Motor / TB6612FNG + Hall"):
 *   TB6612FNG PWMA -> GPIO5  (LEDC PWM)
 *   TB6612FNG AIN1 -> GPIO6  (direction)
 *   TB6612FNG AIN2 -> GPIO7  (direction)
 *   TB6612FNG STBY -> GPIO4 (or tie to 3.3V and set STBY=-1)
 *   Hall end A     -> GPIO1  (active-low recommended, internal pull-up)
 *   Hall end B     -> GPIO0
 *   VM             -> motor supply (per TB6612FNG datasheet)
 *   GND            -> common ground with ESP32
 *
 * Behavior:
 *   Start and the single direction reversal each run at 100% PWM for
 *   CONFIG_MOTOR_KICK_MS (default 400 ms), then cruise at
 *   CONFIG_MOTOR_PWM_DUTY_PERCENT (default 80%).
 *   First end-stop reverses direction. The opposite end-stop brakes and stays stopped.
 *   Debounced Hall edges; the end being left is ignored.
 */

#include "hall_sensor.h"
#include "motor_tb6612fng.h"

#include "esp_app_desc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include <stdint.h>

static const char *TAG = "app";

typedef enum {
    EVT_HALL_A = 0,
    EVT_HALL_B = 1,
} motor_evt_t;

static QueueHandle_t s_motor_q;

static void on_hall(hall_end_t end, void *user_ctx)
{
    (void)user_ctx;
    motor_evt_t evt = (end == HALL_END_A) ? EVT_HALL_A : EVT_HALL_B;
    if (s_motor_q) {
        xQueueSend(s_motor_q, &evt, 0);
    }
}

/**
 * Pick a safe initial direction:
 * - If sitting on A, go forward (toward B)
 * - If sitting on B, go reverse (toward A)
 * - Else use Kconfig default
 */
static motor_dir_t choose_start_dir(void)
{
    bool on_a = hall_sensor_is_detected(HALL_END_A);
    bool on_b = hall_sensor_is_detected(HALL_END_B);

    if (on_a && on_b) {
        ESP_LOGW(TAG, "both Hall sensors active at boot — check wiring/magnets");
        return MOTOR_DIR_STOP;
    }
    if (on_a) {
        ESP_LOGI(TAG, "boot on end A → start FORWARD");
        return MOTOR_DIR_FORWARD;
    }
    if (on_b) {
        ESP_LOGI(TAG, "boot on end B → start REVERSE");
        return MOTOR_DIR_REVERSE;
    }
#if CONFIG_MOTOR_START_DIR_FORWARD
    ESP_LOGI(TAG, "boot mid-travel → start FORWARD");
    return MOTOR_DIR_FORWARD;
#else
    ESP_LOGI(TAG, "boot mid-travel → start REVERSE");
    return MOTOR_DIR_REVERSE;
#endif
}

/** 100% PWM for the kick window, then the caller drops to cruise unless an end-stop arrives first. */
static void begin_kick(motor_dir_t dir, TickType_t *kick_deadline)
{
    /* Drop direction first so the 100% duty is not applied in the old direction. */
    ESP_ERROR_CHECK(motor_tb6612fng_set_dir(MOTOR_DIR_STOP));
    ESP_ERROR_CHECK(motor_tb6612fng_set_duty_percent(100));
    ESP_ERROR_CHECK(motor_tb6612fng_set_dir(dir));
    *kick_deadline = xTaskGetTickCount() + pdMS_TO_TICKS(CONFIG_MOTOR_KICK_MS);
    ESP_LOGI(TAG, "kick %s at 100%% for %dms",
             (dir == MOTOR_DIR_FORWARD) ? "FORWARD" : "REVERSE", CONFIG_MOTOR_KICK_MS);
}

static void motor_control_task(void *arg)
{
    (void)arg;
    motor_evt_t evt;

    ESP_ERROR_CHECK(motor_tb6612fng_enable(true));
    vTaskDelay(pdMS_TO_TICKS(5)); /* STBY wake settling */

    motor_dir_t dir = choose_start_dir();
    if (dir == MOTOR_DIR_STOP) {
        ESP_LOGE(TAG, "cannot start: both ends detected");
        motor_tb6612fng_set_dir(MOTOR_DIR_BRAKE);
        vTaskDelete(NULL);
        return;
    }

    bool reversed = false;
    bool kicking = true;
    TickType_t kick_deadline = 0;
    begin_kick(dir, &kick_deadline);
    ESP_LOGI(TAG, "reciprocation started (cruise=%u%%, kick=%dms @ 100%%)",
             (unsigned)CONFIG_MOTOR_PWM_DUTY_PERCENT, CONFIG_MOTOR_KICK_MS);

    while (true) {
        TickType_t now = xTaskGetTickCount();
        TickType_t wait = portMAX_DELAY;

        if (kicking) {
            if ((int32_t)(kick_deadline - now) <= 0) {
                ESP_ERROR_CHECK(motor_tb6612fng_set_duty_percent(CONFIG_MOTOR_PWM_DUTY_PERCENT));
                kicking = false;
                ESP_LOGI(TAG, "cruise %u%%", (unsigned)CONFIG_MOTOR_PWM_DUTY_PERCENT);
            } else {
                wait = kick_deadline - now;
            }
        }

        if (xQueueReceive(s_motor_q, &evt, wait) != pdTRUE) {
            continue;
        }

        motor_dir_t cur = motor_tb6612fng_get_dir();
        bool at_end = false;

        if (evt == EVT_HALL_A && cur == MOTOR_DIR_REVERSE) {
            ESP_LOGI(TAG, "end A detected (was REVERSE)");
            at_end = true;
        } else if (evt == EVT_HALL_B && cur == MOTOR_DIR_FORWARD) {
            ESP_LOGI(TAG, "end B detected (was FORWARD)");
            at_end = true;
        } else {
            ESP_LOGD(TAG, "hall evt=%d ignored (dir=%d)", (int)evt, (int)cur);
        }

        if (!at_end) {
            continue;
        }

        if (!reversed) {
            motor_dir_t next = (cur == MOTOR_DIR_FORWARD) ? MOTOR_DIR_REVERSE : MOTOR_DIR_FORWARD;
            reversed = true;
            kicking = true;
            begin_kick(next, &kick_deadline);
            continue;
        }

        ESP_LOGI(TAG, "reciprocation done — brake and stay stopped");
        ESP_ERROR_CHECK(motor_tb6612fng_set_dir(MOTOR_DIR_BRAKE));
        break;
    }

    vTaskDelete(NULL);
}

void app_main(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "radar_idf: TB6612FNG + dual Hall reciprocate (ESP32-C3)");
    ESP_LOGI(TAG, "image version : %s", app->version);
    ESP_LOGI(TAG, "project name  : %s", app->project_name);
    ESP_LOGI(TAG, "compile time  : %s %s", app->date, app->time);
    ESP_LOGI(TAG, "IDF version   : %s", app->idf_ver);
    ESP_LOGI(TAG, "secure ver    : %u", (unsigned)app->secure_version);

    s_motor_q = xQueueCreate(8, sizeof(motor_evt_t));
    if (!s_motor_q) {
        ESP_LOGE(TAG, "motor queue alloc failed");
        return;
    }

    ESP_ERROR_CHECK(motor_tb6612fng_init(CONFIG_MOTOR_PWM_GPIO, CONFIG_MOTOR_AIN1_GPIO,
                                         CONFIG_MOTOR_AIN2_GPIO, CONFIG_MOTOR_STBY_GPIO,
                                         CONFIG_MOTOR_PWM_FREQ_HZ, CONFIG_MOTOR_PWM_DUTY_PERCENT));

    hall_sensor_config_t hall_cfg = {
        .gpio_a = CONFIG_HALL_END_A_GPIO,
        .gpio_b = CONFIG_HALL_END_B_GPIO,
#ifdef CONFIG_HALL_ACTIVE_LOW
        .active_low = true,
#else
        .active_low = false,
#endif
        .debounce_ms = CONFIG_HALL_DEBOUNCE_MS,
        .on_detect = on_hall,
        .user_ctx = NULL,
    };
    ESP_ERROR_CHECK(hall_sensor_init(&hall_cfg));

    BaseType_t ok = xTaskCreate(motor_control_task, "motor_ctrl", CONFIG_MOTOR_TASK_STACK, NULL,
                                CONFIG_MOTOR_TASK_PRIORITY, NULL);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "motor_ctrl task create failed");
        motor_tb6612fng_enable(false);
    }
}
