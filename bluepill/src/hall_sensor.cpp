#include "hall_sensor.h"

#include <Arduino.h>

/*
 * Hall End A = PB0 (TIM3_CH3 AF risk)
 * Hall End B = PB1 (TIM3_CH4 AF risk)
 * Force GPIOB input+pull-up via HAL; read IDR directly.
 */
static const uint16_t PIN_MASK_A = GPIO_PIN_0; /* PB0 */
static const uint16_t PIN_MASK_B = GPIO_PIN_1; /* PB1 */

struct HallChannel {
  uint16_t mask;
  bool last_raw;
  bool stable;
  uint32_t change_ms;
};

static HallChannel s_ch[2];
static bool s_active_low = true;
static uint32_t s_debounce_ms = 20;
static HallEventCb s_cb = nullptr;

static bool level_is_detected(bool pin_high)
{
  return s_active_low ? !pin_high : pin_high;
}

static bool read_pin_high(uint16_t mask)
{
  return (GPIOB->IDR & mask) != 0;
}

void hall_sensor_reapply_pins()
{
  __HAL_RCC_GPIOB_CLK_ENABLE();

  GPIO_InitTypeDef gpio = {};
  gpio.Pin = PIN_MASK_A | PIN_MASK_B;
  gpio.Mode = GPIO_MODE_INPUT;
  gpio.Pull = s_active_low ? GPIO_PULLUP : GPIO_PULLDOWN;
  gpio.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &gpio);
}

void hall_sensor_init(bool active_low, uint32_t debounce_ms, HallEventCb cb)
{
  s_active_low = active_low;
  s_debounce_ms = debounce_ms ? debounce_ms : 20;
  s_cb = cb;

  s_ch[0].mask = PIN_MASK_A;
  s_ch[1].mask = PIN_MASK_B;

  hall_sensor_reapply_pins();

  for (int i = 0; i < 2; i++) {
    bool det = level_is_detected(read_pin_high(s_ch[i].mask));
    s_ch[i].last_raw = det;
    s_ch[i].stable = det;
    s_ch[i].change_ms = millis();
  }

  Serial.print("hall: init A=PB0 B=PB1 active_");
  Serial.print(s_active_low ? "low" : "high");
  Serial.print(" debounce=");
  Serial.print(s_debounce_ms);
  Serial.println("ms (GPIOB IDR)");
}

void hall_sensor_poll()
{
  hall_sensor_reapply_pins();

  const uint32_t now = millis();
  for (int i = 0; i < 2; i++) {
    bool det = level_is_detected(read_pin_high(s_ch[i].mask));
    if (det != s_ch[i].last_raw) {
      s_ch[i].last_raw = det;
      s_ch[i].change_ms = now;
    }

    if (s_ch[i].last_raw != s_ch[i].stable) {
      if ((now - s_ch[i].change_ms) >= s_debounce_ms) {
        s_ch[i].stable = s_ch[i].last_raw;
        if (s_ch[i].stable && s_cb) {
          Serial.print("hall: end ");
          Serial.print(i == 0 ? 'A' : 'B');
          Serial.println(" detected");
          s_cb(static_cast<HallEnd>(i));
        }
      }
    }
  }
}

bool hall_sensor_is_detected(HallEnd end)
{
  if (end != HALL_END_A && end != HALL_END_B) {
    return false;
  }
  return level_is_detected(read_pin_high(s_ch[end].mask));
}

bool hall_sensor_raw_high(HallEnd end)
{
  if (end != HALL_END_A && end != HALL_END_B) {
    return true;
  }
  return read_pin_high(s_ch[end].mask);
}
