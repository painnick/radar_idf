#include "hall_sensor.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "hall";

typedef struct {
    int gpio;
    bool last_raw_detected;
    bool stable_detected;
    TickType_t change_tick;
} hall_channel_t;

static hall_channel_t s_ch[2];
static bool s_active_low;
static uint32_t s_debounce_ms;
static hall_event_cb_t s_cb;
static void *s_ctx;
static QueueHandle_t s_evt_q;

static inline bool level_is_detected(int level)
{
    return s_active_low ? (level == 0) : (level != 0);
}

static void IRAM_ATTR hall_isr(void *arg)
{
    int idx = (int)(intptr_t)arg;
    BaseType_t hp = pdFALSE;
    if (s_evt_q) {
        xQueueSendFromISR(s_evt_q, &idx, &hp);
    }
    if (hp) {
        portYIELD_FROM_ISR();
    }
}

static void hall_task(void *arg)
{
    (void)arg;
    int idx;

    while (true) {
        if (xQueueReceive(s_evt_q, &idx, pdMS_TO_TICKS(10)) == pdTRUE) {
            if (idx < 0 || idx > 1) {
                continue;
            }
            int level = gpio_get_level(s_ch[idx].gpio);
            bool det = level_is_detected(level);
            if (det != s_ch[idx].last_raw_detected) {
                s_ch[idx].last_raw_detected = det;
                s_ch[idx].change_tick = xTaskGetTickCount();
            }
        }

        TickType_t now = xTaskGetTickCount();
        for (int i = 0; i < 2; i++) {
            int level = gpio_get_level(s_ch[i].gpio);
            bool det = level_is_detected(level);

            if (det != s_ch[i].last_raw_detected) {
                s_ch[i].last_raw_detected = det;
                s_ch[i].change_tick = now;
            }

            if (s_ch[i].last_raw_detected != s_ch[i].stable_detected) {
                if ((now - s_ch[i].change_tick) >= pdMS_TO_TICKS(s_debounce_ms)) {
                    s_ch[i].stable_detected = s_ch[i].last_raw_detected;
                    if (s_ch[i].stable_detected && s_cb) {
                        ESP_LOGI(TAG, "end %c detected (GPIO %d)",
                                 i == 0 ? 'A' : 'B', s_ch[i].gpio);
                        s_cb((hall_end_t)i, s_ctx);
                    } else if (!s_ch[i].stable_detected) {
                        ESP_LOGD(TAG, "end %c released", i == 0 ? 'A' : 'B');
                    }
                }
            }
        }
    }
}

esp_err_t hall_sensor_init(const hall_sensor_config_t *cfg)
{
    ESP_RETURN_ON_FALSE(cfg != NULL, ESP_ERR_INVALID_ARG, TAG, "cfg null");
    ESP_RETURN_ON_FALSE(cfg->gpio_a >= 0 && cfg->gpio_b >= 0, ESP_ERR_INVALID_ARG, TAG,
                        "GPIO required");
    ESP_RETURN_ON_FALSE(cfg->gpio_a != cfg->gpio_b, ESP_ERR_INVALID_ARG, TAG, "GPIO must differ");

    s_active_low = cfg->active_low;
    s_debounce_ms = cfg->debounce_ms ? cfg->debounce_ms : 20;
    s_cb = cfg->on_detect;
    s_ctx = cfg->user_ctx;

    s_ch[0].gpio = cfg->gpio_a;
    s_ch[1].gpio = cfg->gpio_b;

    s_evt_q = xQueueCreate(8, sizeof(int));
    ESP_RETURN_ON_FALSE(s_evt_q != NULL, ESP_ERR_NO_MEM, TAG, "queue alloc failed");

    uint64_t mask = (1ULL << cfg->gpio_a) | (1ULL << cfg->gpio_b);
    gpio_config_t io = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = s_active_low ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = s_active_low ? GPIO_PULLDOWN_DISABLE : GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "gpio_config failed");

    /* gpio_install_isr_service may already be installed by other components */
    esp_err_t isr_err = gpio_install_isr_service(0);
    if (isr_err != ESP_OK && isr_err != ESP_ERR_INVALID_STATE) {
        return isr_err;
    }

    for (int i = 0; i < 2; i++) {
        int level = gpio_get_level(s_ch[i].gpio);
        bool det = level_is_detected(level);
        s_ch[i].last_raw_detected = det;
        s_ch[i].stable_detected = det;
        s_ch[i].change_tick = xTaskGetTickCount();

        ESP_RETURN_ON_ERROR(
            gpio_isr_handler_add(s_ch[i].gpio, hall_isr, (void *)(intptr_t)i), TAG,
            "isr_handler_add failed");
    }

    BaseType_t ok = xTaskCreate(hall_task, "hall_task", 3072, NULL, 6, NULL);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "task create failed");

    ESP_LOGI(TAG, "init A=GPIO%d B=GPIO%d active_%s debounce=%lums", cfg->gpio_a, cfg->gpio_b,
             s_active_low ? "low" : "high", (unsigned long)s_debounce_ms);
    return ESP_OK;
}

bool hall_sensor_is_detected(hall_end_t end)
{
    if (end != HALL_END_A && end != HALL_END_B) {
        return false;
    }
    int level = gpio_get_level(s_ch[end].gpio);
    return level_is_detected(level);
}
