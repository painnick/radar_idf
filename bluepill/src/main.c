/**
 * WeAct BluePill+ (STM32F103C8) + DRV8871 + dual Hall. STM32Cube HAL.
 *
 * PA6 TIM3_CH1 forward, PA7 TIM3_CH2 reverse.
 * PB0/PB1 Hall, active low. PB12-PB15 DIP mode, ON = GND = 1.
 * PA0 speed, PA1 Mode 15 rest, PA2 Mode 15 fade. PA3-PA5 shown only.
 * USART1 PA9/PA10. PB2 LED, active high.
 * SH1106 I2C1: SCK(SCL) PB6, SDA PB7.
 */

#include "hall_sensor.h"
#include "log.h"
#include "motor_drv8871.h"
#include "oled_sh1106.h"
#include "stm32f1xx_hal.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define PWM_FREQ_HZ 20000U
#define DELAY_POT_FULL_MS 10000U
#define FADE_POT_FULL_MS 3000U
#define ADC_FULL_SCALE 4095U
#define DEFAULT_DUTY_PERCENT 80U
#define HALL_DEBOUNCE_MS 20U
#define MODE_RECIPROCATE 0U
#define MODE_RAMP_REVERSE 15U
#define ADC_CH_SPEED 0U
#define ADC_CH_REST 1U
#define ADC_CH_FADE 2U
#define OLED_HOLD_MS 30000U
#define OLED_ADC_DELTA 100U
#define OLED_POLL_MS 500U
#define SPEED_POLL_MS 100U
#define FADE_POLL_MS 50U

static bool s_done = false;
static bool s_ramping = false;
static bool s_dwelling = false;
static bool s_ramp_then_stop = false;
static uint32_t s_ramp_start_ms = 0;
static uint32_t s_dwell_start_ms = 0;
static uint32_t s_dwell_ms = 0;
static uint32_t s_ramp_ms = 0;
static uint8_t s_ramp_from_duty = 0;
static MotorDir s_ramp_next_dir = MOTOR_DIR_FORWARD;
static uint8_t s_motion_duty = DEFAULT_DUTY_PERCENT;
static uint8_t s_mode = 0;
static bool s_have_reverse = false;
static HallEnd s_reverse_end = HALL_END_A;
static bool s_have_hall_arm = false;
static HallEnd s_hall_arm = HALL_END_A;
static uint32_t s_low_since_ms[2] = {0, 0};
static bool s_latched[2] = {false, false};
static bool s_adc_ready = false;
static bool s_oled_ok = false;
static uint32_t s_oled_hold_until_ms = 0;

void SystemClock_Config(void);
static void gpio_init(void);
static void app_setup(void);
static void app_loop(void);

void SysTick_Handler(void)
{
  HAL_IncTick();
}

void Error_Handler(void)
{
  while (1) {
  }
}

static void delay_us(uint32_t us)
{
  uint32_t start = DWT->CYCCNT;
  uint32_t ticks = us * (SystemCoreClock / 1000000U);
  while ((DWT->CYCCNT - start) < ticks) {
  }
}

static void dwt_init(void)
{
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CYCCNT = 0;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

static void led_on(bool on)
{
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_2, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

static void keep_hall_pins_gpio(void)
{
  TIM3->CCER &= ~(TIM_CCER_CC3E | TIM_CCER_CC4E);
  hall_sensor_reapply_pins();
}

static void log_pin_diag(const char *tag)
{
  uint32_t idr = GPIOB->IDR;
  uint32_t ccer = TIM3->CCER;
  uart_log("%s IDR PB0=%u PB1=%u detA=%u detB=%u CC3E=%u CC4E=%u\r\n",
       tag,
       (idr & GPIO_PIN_0) ? 1U : 0U,
       (idr & GPIO_PIN_1) ? 1U : 0U,
       hall_sensor_is_detected(HALL_END_A) ? 1U : 0U,
       hall_sensor_is_detected(HALL_END_B) ? 1U : 0U,
       (ccer & TIM_CCER_CC3E) ? 1U : 0U,
       (ccer & TIM_CCER_CC4E) ? 1U : 0U);
}

static uint8_t read_dip_mode(void)
{
  const uint16_t pins[4] = {GPIO_PIN_12, GPIO_PIN_13, GPIO_PIN_14, GPIO_PIN_15};
  uint8_t mode = 0;
  for (int i = 0; i < 4; i++) {
    if (HAL_GPIO_ReadPin(GPIOB, pins[i]) == GPIO_PIN_RESET) {
      mode |= (uint8_t)(1U << i);
    }
  }
  return mode;
}

static void log_dip_mode(void)
{
  s_mode = read_dip_mode();
  uart_log("\r\n================================\r\n");
  uart_log(" MODE %s%u   PB15..PB12 = %c%c%c%c\r\n",
       s_mode < 10U ? " " : "", s_mode,
       (s_mode & 8U) ? '1' : '0', (s_mode & 4U) ? '1' : '0',
       (s_mode & 2U) ? '1' : '0', (s_mode & 1U) ? '1' : '0');
  uart_log(" PB15  PB14  PB13  PB12\r\n ");
  for (int bit = 3; bit >= 0; bit--) {
    uart_log("%s", (s_mode & (1U << bit)) ? "ON    " : "OFF   ");
  }
  uart_log("\r\n ON = switch closed to GND = 1\r\n");
  if (s_mode == MODE_RAMP_REVERSE) {
    uart_log(" behavior: the other Hall samples PA0-PA2, fades PA2 (0-3 s), rests PA1 (0-10 s), reverses; the same Hall is ignored\r\n");
  } else if (s_mode == MODE_RECIPROCATE) {
    uart_log(" behavior: first Hall reverses, the other Hall stops\r\n");
  } else {
    uart_log(" behavior: reserved — same as Mode 0\r\n");
  }
  uart_log("================================\r\n");
}

static void adc_hw_init(void)
{
  if (s_adc_ready) {
    return;
  }
  __HAL_RCC_ADC1_CLK_ENABLE();
  RCC_PeriphCLKInitTypeDef clk = {0};
  clk.PeriphClockSelection = RCC_PERIPHCLK_ADC;
  clk.AdcClockSelection = RCC_ADCPCLK2_DIV6;
  HAL_RCCEx_PeriphCLKConfig(&clk);

  ADC1->CR2 |= ADC_CR2_ADON;
  delay_us(2);
  ADC1->CR2 |= ADC_CR2_RSTCAL;
  while ((ADC1->CR2 & ADC_CR2_RSTCAL) != 0U) {
  }
  ADC1->CR2 |= ADC_CR2_CAL;
  while ((ADC1->CR2 & ADC_CR2_CAL) != 0U) {
  }
  ADC1->CR2 &= ~ADC_CR2_CONT;
  ADC1->CR1 &= ~ADC_CR1_SCAN;
  ADC1->SQR1 = 0;
  ADC1->CR2 |= ADC_CR2_EXTSEL | ADC_CR2_EXTTRIG;
  s_adc_ready = true;
}

static void adc_set_pot_sample_time(void)
{
  ADC1->SMPR2 = (ADC1->SMPR2 & ~0x3FFFFU) | 0x3FFFFU;
}

static uint16_t adc_once(uint32_t channel)
{
  uint32_t spins = 0;
  ADC1->CR2 &= ~ADC_CR2_ADON;
  adc_set_pot_sample_time();
  ADC1->CR1 &= ~ADC_CR1_SCAN;
  ADC1->SQR1 = 0;
  ADC1->SQR3 = channel & 0x1FU;
  ADC1->CR2 &= ~ADC_CR2_CONT;
  ADC1->CR2 |= ADC_CR2_EXTSEL | ADC_CR2_EXTTRIG;
  ADC1->CR2 |= ADC_CR2_ADON;
  delay_us(20);
  (void)ADC1->DR;
  ADC1->SR = 0;
  ADC1->CR2 |= ADC_CR2_SWSTART;
  while ((ADC1->SR & ADC_SR_EOC) == 0U) {
    if (++spins > 200000U) {
      return 0;
    }
  }
  return (uint16_t)(ADC1->DR & 0x0FFFU);
}

static uint16_t read_adc_quiet(uint32_t channel)
{
  uint32_t sum = 0;
  adc_hw_init();
  (void)adc_once(channel);
  for (int i = 0; i < 4; i++) {
    sum += adc_once(channel);
  }
  return (uint16_t)((sum + 2U) / 4U);
}

static uint16_t read_adc(uint32_t channel, const char *name)
{
  uint32_t sum = 0;
  const int samples = 8;
  adc_hw_init();
  for (int i = 0; i < 8; i++) {
    (void)adc_once(channel);
  }
  for (int i = 0; i < samples; i++) {
    sum += adc_once(channel);
  }
  uint16_t raw = (uint16_t)((sum + (samples / 2)) / samples);
  uart_log("app: adc %s raw=%u\r\n", name, raw);
  return raw;
}

static uint8_t duty_from_raw(uint16_t raw)
{
  uint32_t pct = ((uint32_t)raw * 100U) / ADC_FULL_SCALE;
  if (pct > 100U) {
    pct = 100U;
  }
  return (uint8_t)pct;
}

static uint32_t delay_ms_from_raw(uint16_t raw)
{
  return ((uint32_t)raw * DELAY_POT_FULL_MS) / ADC_FULL_SCALE;
}

static uint8_t read_motion_duty(void)
{
  uint16_t raw = read_adc(ADC_CH_SPEED, "PA0");
  uint8_t pct = duty_from_raw(raw);
  uart_log("app: pot PA0 raw=%u duty=%u%%\r\n", raw, pct);
  return pct;
}

static void begin_run(MotorDir dir, bool sample_speed)
{
  if (sample_speed) {
    s_motion_duty = read_motion_duty();
  }
  motor_drv8871_set_duty_percent(s_motion_duty);
  motor_drv8871_set_dir(dir);
  keep_hall_pins_gpio();
  uart_log("app: run %s at %u%%\r\n",
       dir == MOTOR_DIR_FORWARD ? "FORWARD" : "REVERSE", s_motion_duty);
  log_pin_diag("app: run");
  motor_drv8871_log_outputs("app: run");
}

static void finish_stop(void)
{
  uart_log("app: brake/stop\r\n");
  motor_drv8871_set_dir(MOTOR_DIR_BRAKE);
  keep_hall_pins_gpio();
  s_done = true;
  led_on(true);
  log_pin_diag("app: stopped");
  motor_drv8871_log_outputs("app: stopped");
}

static MotorDir choose_start_dir(void)
{
  if (hall_sensor_is_detected(HALL_END_B)) {
    uart_log("app: boot on PB1 → start REVERSE\r\n");
    return MOTOR_DIR_REVERSE;
  }
  if (hall_sensor_is_detected(HALL_END_A)) {
    uart_log("app: boot on PB0 → start FORWARD\r\n");
    return MOTOR_DIR_FORWARD;
  }
  uart_log("app: boot mid-travel → start FORWARD\r\n");
  return MOTOR_DIR_FORWARD;
}

static const char *end_name(HallEnd end)
{
  return (end == HALL_END_A) ? "PB0" : "PB1";
}

static void begin_rest_or_reverse(void)
{
  if (s_ramp_then_stop) {
    s_ramp_then_stop = false;
    finish_stop();
    return;
  }
  motor_drv8871_set_duty_percent(0);
  motor_drv8871_set_dir(MOTOR_DIR_BRAKE);
  if (s_dwell_ms == 0U) {
    uart_log("app: rest 0 ms → reverse now\r\n");
    begin_run(s_ramp_next_dir, false);
    return;
  }
  s_dwelling = true;
  s_dwell_start_ms = HAL_GetTick();
  uart_log("app: rest %lu ms\r\n", (unsigned long)s_dwell_ms);
}

static bool start_ramp_then_reverse(HallEnd end)
{
  MotorDir cur = motor_drv8871_get_dir();
  uint16_t fade_raw;
  uint16_t speed_raw;
  uint16_t delay_raw;
  bool in_sequence = s_ramping || s_dwelling;

  s_ramp_then_stop = false;
  if (in_sequence) {
    s_ramp_next_dir = (s_ramp_next_dir == MOTOR_DIR_FORWARD)
                          ? MOTOR_DIR_REVERSE
                          : MOTOR_DIR_FORWARD;
    s_ramp_from_duty = motor_drv8871_get_duty_percent();
    s_ramping = false;
    s_dwelling = false;
  } else if (cur == MOTOR_DIR_FORWARD || cur == MOTOR_DIR_REVERSE) {
    s_ramp_next_dir = (cur == MOTOR_DIR_FORWARD) ? MOTOR_DIR_REVERSE : MOTOR_DIR_FORWARD;
    s_ramp_from_duty = s_motion_duty;
  } else {
    return false;
  }

  fade_raw = read_adc(ADC_CH_FADE, "PA2");
  speed_raw = read_adc(ADC_CH_SPEED, "PA0");
  delay_raw = read_adc(ADC_CH_REST, "PA1");
  s_motion_duty = duty_from_raw(speed_raw);
  s_dwell_ms = delay_ms_from_raw(delay_raw);
  s_ramp_ms = ((uint32_t)fade_raw * FADE_POT_FULL_MS) / ADC_FULL_SCALE;

  uart_log("app: %s LOW → PA0 raw=%u duty=%u%% | PA1 raw=%u rest=%lu ms | PA2 raw=%u fade=%lu ms\r\n",
       end_name(end), speed_raw, s_motion_duty, delay_raw,
       (unsigned long)s_dwell_ms, fade_raw, (unsigned long)s_ramp_ms);

  if (s_ramp_ms == 0U) {
    begin_rest_or_reverse();
    return true;
  }
  s_ramping = true;
  s_ramp_start_ms = HAL_GetTick();
  return true;
}

static bool start_mode0_fade(HallEnd end, bool then_stop)
{
  uint16_t fade_raw;
  if (then_stop) {
    if (s_ramping && s_ramp_then_stop) {
      return false;
    }
    s_ramp_from_duty = s_ramping ? motor_drv8871_get_duty_percent() : s_motion_duty;
    s_ramping = false;
    s_dwelling = false;
    s_ramp_then_stop = true;
    s_dwell_ms = 0U;
    fade_raw = read_adc(ADC_CH_FADE, "PA2");
    s_ramp_ms = ((uint32_t)fade_raw * FADE_POT_FULL_MS) / ADC_FULL_SCALE;
    uart_log("app: other %s LOW → PA2 raw=%u fade=%lu ms → brake/stop\r\n",
         end_name(end), fade_raw, (unsigned long)s_ramp_ms);
    if (s_ramp_ms == 0U) {
      s_ramp_then_stop = false;
      finish_stop();
      return true;
    }
    s_ramping = true;
    s_ramp_start_ms = HAL_GetTick();
    return true;
  } else {
    MotorDir cur = motor_drv8871_get_dir();
    uint16_t speed_raw;
    if (cur != MOTOR_DIR_FORWARD && cur != MOTOR_DIR_REVERSE) {
      return false;
    }
    s_ramp_next_dir = (cur == MOTOR_DIR_FORWARD) ? MOTOR_DIR_REVERSE : MOTOR_DIR_FORWARD;
    s_ramp_from_duty = s_motion_duty;
    s_ramp_then_stop = false;
    s_dwell_ms = 0U;
    fade_raw = read_adc(ADC_CH_FADE, "PA2");
    speed_raw = read_adc(ADC_CH_SPEED, "PA0");
    s_motion_duty = duty_from_raw(speed_raw);
    s_ramp_ms = ((uint32_t)fade_raw * FADE_POT_FULL_MS) / ADC_FULL_SCALE;
    uart_log("app: first %s LOW → PA0 raw=%u duty=%u%% | PA2 raw=%u fade=%lu ms → reverse\r\n",
         end_name(end), speed_raw, s_motion_duty, fade_raw, (unsigned long)s_ramp_ms);
    if (s_ramp_ms == 0U) {
      begin_rest_or_reverse();
      return true;
    }
    s_ramping = true;
    s_ramp_start_ms = HAL_GetTick();
    return true;
  }
}

static void service_ramp(void)
{
  static uint32_t last_fade_poll_ms = 0;
  if (s_ramping) {
    uint32_t now = HAL_GetTick();
    uint32_t elapsed = now - s_ramp_start_ms;
    uint8_t duty;
    if (s_mode == MODE_RAMP_REVERSE && (now - last_fade_poll_ms) >= FADE_POLL_MS) {
      last_fade_poll_ms = now;
      s_ramp_ms = ((uint32_t)read_adc_quiet(ADC_CH_FADE) * FADE_POT_FULL_MS) / ADC_FULL_SCALE;
    }
    if (elapsed >= s_ramp_ms) {
      s_ramping = false;
      uart_log("app: fade done\r\n");
      begin_rest_or_reverse();
      return;
    }
    duty = (uint8_t)(((uint32_t)s_ramp_from_duty * (s_ramp_ms - elapsed)) / s_ramp_ms);
    motor_drv8871_set_duty_percent(duty);
    return;
  }
  if (s_dwelling) {
    static uint32_t last_dwell_poll_ms = 0;
    uint32_t now = HAL_GetTick();
    if (s_mode == MODE_RAMP_REVERSE && (now - last_dwell_poll_ms) >= FADE_POLL_MS) {
      last_dwell_poll_ms = now;
      s_dwell_ms = delay_ms_from_raw(read_adc_quiet(ADC_CH_REST));
    }
    if ((int32_t)(now - s_dwell_start_ms) >= (int32_t)s_dwell_ms) {
      s_dwelling = false;
      uart_log("app: rest done → reverse at sampled PA0 duty\r\n");
      begin_run(s_ramp_next_dir, false);
    }
  }
}

static void on_hall_confirmed(HallEnd end)
{
  if (s_mode == MODE_RAMP_REVERSE) {
    if (s_have_hall_arm && end == s_hall_arm) {
      uart_log("app: %s LOW again → ignore\r\n", end_name(end));
      return;
    }
    if (start_ramp_then_reverse(end)) {
      s_have_hall_arm = true;
      s_hall_arm = end;
    }
    return;
  }
  if (!s_have_reverse) {
    if (start_mode0_fade(end, false)) {
      s_have_reverse = true;
      s_reverse_end = end;
    }
    return;
  }
  if (end != s_reverse_end) {
    (void)start_mode0_fade(end, true);
  }
}

static void seed_latches(void)
{
  const HallEnd ends[2] = {HALL_END_A, HALL_END_B};
  for (int i = 0; i < 2; i++) {
    if (hall_sensor_is_detected(ends[i])) {
      s_low_since_ms[i] = HAL_GetTick();
      s_latched[i] = true;
      uart_log("app: seed latch %s\r\n", end_name(ends[i]));
    }
  }
  if (hall_sensor_is_detected(HALL_END_A) != hall_sensor_is_detected(HALL_END_B)) {
    s_have_hall_arm = true;
    s_hall_arm = hall_sensor_is_detected(HALL_END_A) ? HALL_END_A : HALL_END_B;
    uart_log("app: arm %s (same Hall ignored until the other)\r\n", end_name(s_hall_arm));
  }
}

static void format_u16_commas(char *out, size_t n, uint16_t value)
{
  if (value >= 1000U) {
    snprintf(out, n, "%u,%03u", (unsigned)(value / 1000U), (unsigned)(value % 1000U));
  } else {
    snprintf(out, n, "%u", (unsigned)value);
  }
}

static bool is_supported_mode(uint8_t mode)
{
  return (mode == MODE_RECIPROCATE || mode == MODE_RAMP_REVERSE);
}

static void start_active_mode(void)
{
  s_done = false;
  s_ramping = false;
  s_dwelling = false;
  s_ramp_then_stop = false;
  s_have_reverse = false;
  s_have_hall_arm = false;
  s_low_since_ms[0] = 0;
  s_low_since_ms[1] = 0;
  s_latched[0] = false;
  s_latched[1] = false;

  if (!is_supported_mode(s_mode)) {
    uart_log("app: unsupported mode %u → stop\r\n", s_mode);
    motor_drv8871_set_dir(MOTOR_DIR_BRAKE);
    keep_hall_pins_gpio();
    led_on(true);
    return;
  }

  seed_latches();
  if (hall_sensor_is_detected(HALL_END_A) && hall_sensor_is_detected(HALL_END_B)) {
    uart_log("app: both Hall LOW → STOP\r\n");
    finish_stop();
    return;
  }
  begin_run(choose_start_dir(), true);
  uart_log("app: started mode %u (duty=%u%%)\r\n", s_mode, s_motion_duty);
}

static void service_oled(void)
{
  static uint32_t last_poll_ms = 0;
  static bool display_on = true;
  static bool have_prev = false;
  static uint16_t prev_raw[6];
  uint32_t now = HAL_GetTick();
  uint16_t raw[6];
  uint32_t rest_ms;
  uint32_t fade_ms;
  char num[8];
  char extra[8];
  char line[22];
  bool changed = false;
  if (s_oled_ok && display_on && (int32_t)(now - s_oled_hold_until_ms) >= 0) {
    display_on = false;
    (void)oled_sh1106_set_on(false);
  }
  if ((now - last_poll_ms) < OLED_POLL_MS) {
    return;
  }
  last_poll_ms = now;
  {
    uint8_t dip = read_dip_mode();
    if (dip != s_mode) {
      s_mode = dip;
      start_active_mode();
      changed = true;
    }
  }
  if (!s_oled_ok) {
    return;
  }
  for (int i = 0; i < 6; i++) {
    raw[i] = read_adc_quiet((uint32_t)i);
  }
  if (have_prev) {
    /* Wake on ADC channels used by the active mode: PA0+PA2 (Mode 0), PA0+PA1+PA2 (Mode 15). */
    const uint8_t wake_mask = (s_mode == MODE_RAMP_REVERSE) ? 0x07U
                              : (s_mode == MODE_RECIPROCATE) ? 0x05U
                                                             : 0x00U;
    for (uint8_t i = 0; i < 3U; i++) {
      if ((wake_mask & (1U << i)) == 0U) {
        continue;
      }
      int32_t delta = (int32_t)raw[i] - (int32_t)prev_raw[i];
      if (delta >= (int32_t)OLED_ADC_DELTA || delta <= -(int32_t)OLED_ADC_DELTA) {
        changed = true;
        break;
      }
    }
  }
  for (int i = 0; i < 6; i++) {
    prev_raw[i] = raw[i];
  }
  have_prev = true;
  if (changed) {
    s_oled_hold_until_ms = now + OLED_HOLD_MS;
    if (!display_on) {
      display_on = true;
      (void)oled_sh1106_set_on(true);
    }
  }
  if (!display_on) {
    return;
  }
  oled_sh1106_clear();
  snprintf(line, sizeof line, "Mode %u %c%c%c%c", s_mode,
           (s_mode & 8U) ? '1' : '0', (s_mode & 4U) ? '1' : '0',
           (s_mode & 2U) ? '1' : '0', (s_mode & 1U) ? '1' : '0');
  oled_sh1106_text_y(0, line);
  oled_sh1106_hline(9);
  if (s_mode != MODE_RECIPROCATE && s_mode != MODE_RAMP_REVERSE) {
    oled_sh1106_text_y(12, "Not supported");
    (void)oled_sh1106_flush();
    return;
  }
  format_u16_commas(num, sizeof num, raw[0]);
  snprintf(extra, sizeof extra, "%u%%", duty_from_raw(raw[0]));
  snprintf(line, sizeof line, "Speed %5s %6s", num, extra);
  oled_sh1106_text_y(12, line);
  if (s_mode == MODE_RAMP_REVERSE) {
    rest_ms = delay_ms_from_raw(raw[1]);
    format_u16_commas(num, sizeof num, raw[1]);
    snprintf(extra, sizeof extra, "%lu.%02lus",
             (unsigned long)(rest_ms / 1000U),
             (unsigned long)((rest_ms % 1000U) / 10U));
    snprintf(line, sizeof line, "Delay %5s %6s", num, extra);
    oled_sh1106_text_y(20, line);
  }
  fade_ms = ((uint32_t)raw[2] * FADE_POT_FULL_MS) / ADC_FULL_SCALE;
  format_u16_commas(num, sizeof num, raw[2]);
  snprintf(extra, sizeof extra, "%lu.%02lus",
           (unsigned long)(fade_ms / 1000U),
           (unsigned long)((fade_ms % 1000U) / 10U));
  snprintf(line, sizeof line, "Fade  %5s %6s", num, extra);
  oled_sh1106_text_y(s_mode == MODE_RAMP_REVERSE ? 28U : 20U, line);
  (void)oled_sh1106_flush();
}

static void service_halls(void)
{
  const HallEnd ends[2] = {HALL_END_A, HALL_END_B};
  uint32_t now;
  if (s_done) {
    motor_drv8871_set_dir(MOTOR_DIR_BRAKE);
    led_on(true);
    return;
  }
  keep_hall_pins_gpio();
  now = HAL_GetTick();
  for (int i = 0; i < 2; i++) {
    if (hall_sensor_is_detected(ends[i])) {
      if (s_low_since_ms[i] == 0U) {
        s_low_since_ms[i] = now;
      }
      if (!s_latched[i] && (now - s_low_since_ms[i]) >= HALL_DEBOUNCE_MS) {
        s_latched[i] = true;
        on_hall_confirmed(ends[i]);
        if (s_done) {
          return;
        }
      }
    } else {
      s_low_since_ms[i] = 0;
      s_latched[i] = false;
    }
  }
}

static void app_setup(void)
{
  led_on(false);
  HAL_Delay(200);
  uart_log("\r\nradar: DRV8871 (STM32Cube HAL)\r\n");
  uart_log("image version : 2.0.1-stm32cube\r\n");
  uart_log("UART: USART1 PA9=TX PA10=RX @115200\r\n");
  uart_log("first PB0/PB1 LOW → reverse | other pin LOW → stop\r\n");
  uart_log("PA0-PA2 sampled when a reverse starts\r\n");
  uart_log("compile time  : %s %s\r\n", __DATE__, __TIME__);
  s_oled_ok = oled_sh1106_init();
  if (s_oled_ok) {
    s_oled_hold_until_ms = HAL_GetTick() + OLED_HOLD_MS;
    uart_log("oled: SH1106 I2C1 SCK=PB6 SDA=PB7 addr=0x%02X\r\n", oled_sh1106_address());
    uart_log("oled: on for %lus, wake if ADC moves by %u\r\n",
             (unsigned long)(OLED_HOLD_MS / 1000U), OLED_ADC_DELTA);
  } else {
    uart_log("oled: init failed\r\n");
  }

  motor_drv8871_init(PWM_FREQ_HZ, DEFAULT_DUTY_PERCENT);
  hall_sensor_init(true, HALL_DEBOUNCE_MS, 0);
  keep_hall_pins_gpio();
  motor_drv8871_enable(true);
  log_pin_diag("app: after init");

  log_dip_mode();
  start_active_mode();
}

static void service_speed(void)
{
  static uint32_t last_poll_ms = 0;
  uint32_t now = HAL_GetTick();
  MotorDir dir = motor_drv8871_get_dir();
  uint8_t duty;
  if (s_done || s_ramping || s_dwelling ||
      (dir != MOTOR_DIR_FORWARD && dir != MOTOR_DIR_REVERSE)) {
    return;
  }
  if ((now - last_poll_ms) < SPEED_POLL_MS) {
    return;
  }
  last_poll_ms = now;
  duty = duty_from_raw(read_adc_quiet(ADC_CH_SPEED));
  if (duty != s_motion_duty) {
    s_motion_duty = duty;
    motor_drv8871_set_duty_percent(duty);
  }
}

static void app_loop(void)
{
  service_oled();
  hall_sensor_poll();
  if (!is_supported_mode(s_mode) || s_done) {
    led_on(true);
    motor_drv8871_set_dir(MOTOR_DIR_BRAKE);
    return;
  }
  led_on((HAL_GetTick() % 500U) < 250U);
  if (s_ramping || s_dwelling) {
    service_ramp();
  } else {
    service_speed();
  }
  service_halls();
}

static void gpio_init(void)
{
  GPIO_InitTypeDef gpio = {0};
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  gpio.Pin = GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_4 | GPIO_PIN_5;
  gpio.Mode = GPIO_MODE_ANALOG;
  gpio.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOA, &gpio);

  gpio.Pin = GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_14 | GPIO_PIN_15;
  gpio.Mode = GPIO_MODE_INPUT;
  gpio.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(GPIOB, &gpio);

  gpio.Pin = GPIO_PIN_2;
  gpio.Mode = GPIO_MODE_OUTPUT_PP;
  gpio.Pull = GPIO_NOPULL;
  gpio.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &gpio);
}

void SystemClock_Config(void)
{
  RCC_OscInitTypeDef osc = {0};
  RCC_ClkInitTypeDef clk = {0};

  osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  osc.HSEState = RCC_HSE_ON;
  osc.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
  osc.PLL.PLLState = RCC_PLL_ON;
  osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  osc.PLL.PLLMUL = RCC_PLL_MUL9;
  if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
    Error_Handler();
  }

  clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                  RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
  clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
  clk.APB1CLKDivider = RCC_HCLK_DIV2;
  clk.APB2CLKDivider = RCC_HCLK_DIV1;
  if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_2) != HAL_OK) {
    Error_Handler();
  }
}

int main(void)
{
  HAL_Init();
  SystemClock_Config();
  dwt_init();
  gpio_init();
  log_init();
  app_setup();
  while (1) {
    app_loop();
  }
}
