#pragma once

#include <stdint.h>

enum HallEnd {
  HALL_END_A = 0, /* PB0 */
  HALL_END_B = 1, /* PB1 */
};

typedef void (*HallEventCb)(HallEnd end);

void hall_sensor_init(bool active_low, uint32_t debounce_ms, HallEventCb cb);
/** Re-force PB0/PB1 as GPIO inputs (call after TIM3 PWM setup). */
void hall_sensor_reapply_pins();
void hall_sensor_poll();
bool hall_sensor_is_detected(HallEnd end);
/** Raw pin level: true = electrical HIGH. */
bool hall_sensor_raw_high(HallEnd end);
