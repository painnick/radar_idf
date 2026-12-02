#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
  HALL_END_A = 0, /* PB0 */
  HALL_END_B = 1, /* PB1 */
} HallEnd;

typedef void (*HallEventCb)(HallEnd end);

void hall_sensor_init(bool active_low, uint32_t debounce_ms, HallEventCb cb);
void hall_sensor_reapply_pins(void);
void hall_sensor_poll(void);
bool hall_sensor_is_detected(HallEnd end);
bool hall_sensor_raw_high(HallEnd end);
