#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HALL_END_A = 0,
    HALL_END_B = 1,
} hall_end_t;

typedef void (*hall_event_cb_t)(hall_end_t end, void *user_ctx);

typedef struct {
    int gpio_a;
    int gpio_b;
    bool active_low;       /* true: detected when pin is LOW */
    uint32_t debounce_ms;
    hall_event_cb_t on_detect;
    void *user_ctx;
} hall_sensor_config_t;

/**
 * @brief Install GPIO ISR service, configure both Hall pins, start debounce task.
 *
 * Calls on_detect only on a stable "detected" edge (after debounce).
 */
esp_err_t hall_sensor_init(const hall_sensor_config_t *cfg);

/** True if the given end-stop currently reads as detected (level, no debounce). */
bool hall_sensor_is_detected(hall_end_t end);

#ifdef __cplusplus
}
#endif
