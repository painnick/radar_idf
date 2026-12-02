#include "hall_sensor.h"

#include "log.h"
#include "stm32f1xx_hal.h"

static const uint16_t PIN_MASK_A = GPIO_PIN_0;
static const uint16_t PIN_MASK_B = GPIO_PIN_1;

typedef struct {
  uint16_t mask;
  bool last_raw;
  bool stable;
  uint32_t change_ms;
} HallChannel;

static HallChannel s_ch[2];
static bool s_active_low = true;
static uint32_t s_debounce_ms = 20;
static HallEventCb s_cb = 0;

static bool level_is_detected(bool pin_high)
{
  return s_active_low ? !pin_high : pin_high;
}

static bool read_pin_high(uint16_t mask)
{
  return (GPIOB->IDR & mask) != 0U;
}

void hall_sensor_reapply_pins(void)
{
  GPIO_InitTypeDef gpio = {0};
  __HAL_RCC_GPIOB_CLK_ENABLE();
  gpio.Pin = PIN_MASK_A | PIN_MASK_B;
  gpio.Mode = GPIO_MODE_INPUT;
  gpio.Pull = s_active_low ? GPIO_PULLUP : GPIO_PULLDOWN;
  gpio.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &gpio);
}

void hall_sensor_init(bool active_low, uint32_t debounce_ms, HallEventCb cb)
{
  s_active_low = active_low;
  s_debounce_ms = debounce_ms ? debounce_ms : 20U;
  s_cb = cb;
  s_ch[0].mask = PIN_MASK_A;
  s_ch[1].mask = PIN_MASK_B;
  hall_sensor_reapply_pins();
  for (int i = 0; i < 2; i++) {
    bool det = level_is_detected(read_pin_high(s_ch[i].mask));
    s_ch[i].last_raw = det;
    s_ch[i].stable = det;
    s_ch[i].change_ms = HAL_GetTick();
  }
  uart_log("hall: init A=PB0 B=PB1 active_%s debounce=%lums (GPIOB IDR)\r\n",
       s_active_low ? "low" : "high", (unsigned long)s_debounce_ms);
}

void hall_sensor_poll(void)
{
  uint32_t now = HAL_GetTick();
  hall_sensor_reapply_pins();
  for (int i = 0; i < 2; i++) {
    bool det = level_is_detected(read_pin_high(s_ch[i].mask));
    if (det != s_ch[i].last_raw) {
      s_ch[i].last_raw = det;
      s_ch[i].change_ms = now;
    }
    if (s_ch[i].last_raw != s_ch[i].stable &&
        (now - s_ch[i].change_ms) >= s_debounce_ms) {
      s_ch[i].stable = s_ch[i].last_raw;
      if (s_ch[i].stable && s_cb) {
        uart_log("hall: end %c detected\r\n", i == 0 ? 'A' : 'B');
        s_cb((HallEnd)i);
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
