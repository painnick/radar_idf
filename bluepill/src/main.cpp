/**
 * STM32 Bluepill + DRV8871 + dual Hall
 *
 * Pinmap:
 *   DRV8871 IN1 -> PA6 (TIM3_CH1 PWM)
 *   DRV8871 IN2 -> PA7 (TIM3_CH2 PWM)
 *   First of PB0/PB1 to go LOW(GND) -> reverse direction
 *   The other pin LOW(GND)           -> brake and stay stopped
 *   PA0–PA5     -> reserved for potentiometers (ADC, 0–3.3 V)
 *   Speed pot    -> PA0. 0–3.3 V = 0–100%. 10 nF from wiper to GND.
 *   Mode 15 rest -> PA1. 0–3.3 V = 0–10 s. 10 nF from wiper to GND.
 *   Mode 15 fade -> PA2. 0–3.3 V = 0–3 s. 10 nF from wiper to GND.
 *   Mode 15 reads PA0–PA2 together when a reverse starts. PA3–PA5 unused.
 *   Mode DIP    -> PB12..PB15 (bit0..bit3). ON = GND = 1. Read at start.
 *   UART TX/RX  -> PA9 / PA10 @ 115200
 *   PC13 LED    -> blink while running; solid ON after stop
 */

#include <Arduino.h>

#include "hall_sensor.h"
#include "motor_drv8871.h"

static const uint32_t PWM_FREQ_HZ = 20000;
static const int PIN_SPEED_POT = PA0;
static const int PIN_DELAY_POT = PA1;
static const int PIN_FADE_POT = PA2;
static const uint32_t DELAY_POT_FULL_MS = 10000;
static const uint32_t FADE_POT_FULL_MS = 3000;
static const uint16_t ADC_FULL_SCALE = 4095;
static const uint8_t DEFAULT_DUTY_PERCENT = 80;
static const uint32_t HALL_DEBOUNCE_MS = 20;
static const uint8_t MODE_RECIPROCATE = 0;
static const uint8_t MODE_RAMP_REVERSE = 15;
static const bool HALL_ACTIVE_LOW = true;
static const bool START_DIR_FORWARD = true;

static bool s_done = false;
static bool s_ramping = false;
static bool s_dwelling = false;
static uint32_t s_ramp_start_ms = 0;
static uint32_t s_dwell_start_ms = 0;
static uint32_t s_dwell_ms = 0;
static uint32_t s_ramp_ms = 0;
static uint8_t s_ramp_from_duty = 0;
static MotorDir s_ramp_next_dir = MOTOR_DIR_FORWARD;
static uint8_t s_motion_duty = DEFAULT_DUTY_PERCENT;
static const int PIN_MODE_BIT[4] = {PB12, PB13, PB14, PB15};
static uint8_t s_mode = 0;

/* First confirmed LOW reverses. The other pin's LOW stops. */
static bool s_have_reverse = false;
static HallEnd s_reverse_end = HALL_END_A;
static uint32_t s_low_since_ms[2] = {0, 0};
static bool s_latched[2] = {false, false};

static void disable_tim3_ch3_ch4()
{
  __HAL_RCC_TIM3_CLK_ENABLE();
  CLEAR_BIT(TIM3->CCER, TIM_CCER_CC3E | TIM_CCER_CC4E);
}

static void led_on(bool on)
{
  digitalWrite(PC13, on ? LOW : HIGH);
}

static void log_pin_diag(const char *tag)
{
  const uint32_t idr = GPIOB->IDR;
  const uint32_t ccer = TIM3->CCER;
  Serial.print(tag);
  Serial.print(" IDR PB0=");
  Serial.print((idr & GPIO_PIN_0) ? 1 : 0);
  Serial.print(" PB1=");
  Serial.print((idr & GPIO_PIN_1) ? 1 : 0);
  Serial.print(" detA=");
  Serial.print(hall_sensor_is_detected(HALL_END_A) ? 1 : 0);
  Serial.print(" detB=");
  Serial.print(hall_sensor_is_detected(HALL_END_B) ? 1 : 0);
  Serial.print(" CC3E=");
  Serial.print((ccer & TIM_CCER_CC3E) ? 1 : 0);
  Serial.print(" CC4E=");
  Serial.println((ccer & TIM_CCER_CC4E) ? 1 : 0);
}

static uint8_t read_dip_mode()
{
  uint8_t mode = 0;
  for (int i = 0; i < 4; i++) {
    pinMode(PIN_MODE_BIT[i], INPUT_PULLUP);
    if (digitalRead(PIN_MODE_BIT[i]) == LOW) {
      mode |= static_cast<uint8_t>(1u << i);
    }
  }
  return mode;
}

static void log_dip_mode()
{
  s_mode = read_dip_mode();
  Serial.println();
  Serial.println("================================");
  Serial.print(" MODE ");
  if (s_mode < 10) {
    Serial.print(' ');
  }
  Serial.print(s_mode);
  Serial.print("   PB15..PB12 = ");
  for (int bit = 3; bit >= 0; bit--) {
    Serial.print((s_mode & (1u << bit)) ? '1' : '0');
  }
  Serial.println();
  Serial.println(" PB15  PB14  PB13  PB12");
  Serial.print(" ");
  for (int bit = 3; bit >= 0; bit--) {
    Serial.print((s_mode & (1u << bit)) ? "ON    " : "OFF   ");
  }
  Serial.println();
  Serial.println(" ON = switch closed to GND = 1");
  if (s_mode == MODE_RAMP_REVERSE) {
    Serial.println(" behavior: each PB0/PB1 samples PA0-PA2, fades PA2 (0-3 s), rests PA1 (0-10 s), reverses");
  } else if (s_mode == MODE_RECIPROCATE) {
    Serial.println(" behavior: first Hall reverses, the other Hall stops");
  } else {
    Serial.println(" behavior: reserved — same as Mode 0");
  }
  Serial.println("================================");
  Serial.flush();
}

static void adc_hw_init()
{
  static bool ready = false;
  if (ready) {
    return;
  }

  __HAL_RCC_ADC1_CLK_ENABLE();
  RCC_PeriphCLKInitTypeDef clk = {};
  clk.PeriphClockSelection = RCC_PERIPHCLK_ADC;
  clk.AdcClockSelection = RCC_ADCPCLK2_DIV6;
  HAL_RCCEx_PeriphCLKConfig(&clk);

  /* analogRead() reconfigures this ADC with a 13.5-cycle sample and then
   * disables it, so the pot path owns ADC1 directly. */
  ADC1->CR2 |= ADC_CR2_ADON;
  delayMicroseconds(2);
  ADC1->CR2 |= ADC_CR2_RSTCAL;
  while ((ADC1->CR2 & ADC_CR2_RSTCAL) != 0U) {
  }
  ADC1->CR2 |= ADC_CR2_CAL;
  while ((ADC1->CR2 & ADC_CR2_CAL) != 0U) {
  }
  ADC1->CR2 &= ~ADC_CR2_CONT;
  ADC1->CR1 &= ~ADC_CR1_SCAN;
  ADC1->SQR1 = 0;
  /* EXTSEL = 111: software start. */
  ADC1->CR2 |= ADC_CR2_EXTSEL | ADC_CR2_EXTTRIG;
  ready = true;
}

static uint32_t adc_channel_of(int pin)
{
  const PinName name = digitalPinToPinName(static_cast<pin_size_t>(pin));
  const uint32_t function = pinmap_function(name, PinMap_ADC);
  if (function == static_cast<uint32_t>(NC)) {
    return 0U;
  }
  return STM_PIN_CHANNEL(function);
}

/* 239.5 cycles on PA0–PA2. At 12 MHz that is about 20 us. */
static void adc_set_pot_sample_time()
{
  ADC1->SMPR2 = (ADC1->SMPR2 & ~0x1FFU) | 0x1FFU;
}

static uint16_t adc_once(uint32_t channel)
{
  /* Drop ADON so the new SQ1 is the channel that actually converts.
   * A back-to-back SWSTART kept the previous pin, so PA1 (read first)
   * repeated PA0 and a high speed pot became a 10 s rest. */
  ADC1->CR2 &= ~ADC_CR2_ADON;
  adc_set_pot_sample_time();
  ADC1->CR1 &= ~ADC_CR1_SCAN;
  ADC1->SQR1 = 0;
  ADC1->SQR3 = channel & 0x1FU;
  ADC1->CR2 &= ~ADC_CR2_CONT;
  ADC1->CR2 |= ADC_CR2_EXTSEL | ADC_CR2_EXTTRIG;
  ADC1->CR2 |= ADC_CR2_ADON;
  delayMicroseconds(20);
  (void)ADC1->DR;
  ADC1->SR = 0;
  ADC1->CR2 |= ADC_CR2_SWSTART;

  uint32_t spins = 0;
  while ((ADC1->SR & ADC_SR_EOC) == 0U) {
    if (++spins > 200000U) {
      return 0;
    }
  }
  return static_cast<uint16_t>(ADC1->DR & 0x0FFFU);
}

static uint16_t read_adc(int pin)
{
  adc_hw_init();
  pinMode(pin, INPUT_ANALOG);
  const uint32_t channel = adc_channel_of(pin);
  /* The previous channel is still on the sample capacitor. Throw those
   * conversions away, then average only this pin. */
  for (int i = 0; i < 8; i++) {
    (void)adc_once(channel);
  }
  uint32_t sum = 0;
  const int samples = 8;
  for (int i = 0; i < samples; i++) {
    sum += adc_once(channel);
  }
  const uint16_t raw = static_cast<uint16_t>((sum + (samples / 2)) / samples);
  const char *name = "PA0";
  if (pin == PIN_DELAY_POT) {
    name = "PA1";
  } else if (pin == PIN_FADE_POT) {
    name = "PA2";
  }
  Serial.print("app: adc ");
  Serial.print(name);
  Serial.print(" raw=");
  Serial.println(raw);
  return raw;
}

static uint8_t duty_from_raw(uint16_t raw)
{
  uint32_t pct = (static_cast<uint32_t>(raw) * 100U) / ADC_FULL_SCALE;
  if (pct > 100) {
    pct = 100;
  }
  return static_cast<uint8_t>(pct);
}

static uint32_t delay_ms_from_raw(uint16_t raw)
{
  return (static_cast<uint32_t>(raw) * DELAY_POT_FULL_MS) / ADC_FULL_SCALE;
}

static uint8_t read_motion_duty()
{
  const uint16_t raw = read_adc(PIN_SPEED_POT);
  const uint8_t pct = duty_from_raw(raw);
  Serial.print("app: pot PA0 raw=");
  Serial.print(raw);
  Serial.print(" duty=");
  Serial.print(pct);
  Serial.println("%");
  return pct;
}

static void begin_kick(MotorDir dir, bool sample_speed)
{
  if (sample_speed) {
    s_motion_duty = read_motion_duty();
  }
  motor_drv8871_set_duty_percent(s_motion_duty);
  motor_drv8871_set_dir(dir);
  disable_tim3_ch3_ch4();
  hall_sensor_reapply_pins();
  Serial.print("app: run ");
  Serial.print(dir == MOTOR_DIR_FORWARD ? "FORWARD" : "REVERSE");
  Serial.print(" at ");
  Serial.print(s_motion_duty);
  Serial.println("%");
  log_pin_diag("app: run");
  motor_drv8871_log_outputs("app: run");
}

static void finish_stop()
{
  Serial.println("app: brake/stop");
  motor_drv8871_set_dir(MOTOR_DIR_BRAKE);
  disable_tim3_ch3_ch4();
  hall_sensor_reapply_pins();
  s_done = true;
  led_on(true);
  log_pin_diag("app: stopped");
  motor_drv8871_log_outputs("app: stopped");
}

static MotorDir choose_start_dir()
{
  const bool on_a = hall_sensor_is_detected(HALL_END_A);
  const bool on_b = hall_sensor_is_detected(HALL_END_B);

  if (on_b) {
    Serial.println("app: boot on PB1 → start REVERSE");
    return MOTOR_DIR_REVERSE;
  }
  if (on_a) {
    Serial.println("app: boot on PB0 → start FORWARD");
    return MOTOR_DIR_FORWARD;
  }
  if (START_DIR_FORWARD) {
    Serial.println("app: boot mid-travel → start FORWARD");
    return MOTOR_DIR_FORWARD;
  }
  Serial.println("app: boot mid-travel → start REVERSE");
  return MOTOR_DIR_REVERSE;
}

static const char *end_name(HallEnd end)
{
  return (end == HALL_END_A) ? "PB0" : "PB1";
}

static void begin_rest_or_reverse()
{
  motor_drv8871_set_duty_percent(0);
  motor_drv8871_set_dir(MOTOR_DIR_BRAKE);
  if (s_dwell_ms == 0) {
    Serial.println("app: rest 0 ms → reverse now");
    begin_kick(s_ramp_next_dir, false);
    return;
  }
  s_dwelling = true;
  s_dwell_start_ms = millis();
  Serial.print("app: rest ");
  Serial.print(s_dwell_ms);
  Serial.println(" ms");
}

static void start_ramp_then_reverse(HallEnd end)
{
  MotorDir cur = motor_drv8871_get_dir();
  if (cur != MOTOR_DIR_FORWARD && cur != MOTOR_DIR_REVERSE) {
    return;
  }
  if (s_ramping || s_dwelling) {
    return;
  }

  /* Fade from the duty already on the motor. Read the pots after that,
   * so a higher new PA0 cannot become the start of the fade. */
  s_ramp_from_duty = s_motion_duty;
  s_ramp_next_dir = (cur == MOTOR_DIR_FORWARD) ? MOTOR_DIR_REVERSE : MOTOR_DIR_FORWARD;
  s_dwelling = false;

  /* PA1 last. It is the rest time, and it was the read that kept PA0. */
  const uint16_t fade_raw = read_adc(PIN_FADE_POT);
  const uint16_t speed_raw = read_adc(PIN_SPEED_POT);
  const uint16_t delay_raw = read_adc(PIN_DELAY_POT);
  s_motion_duty = duty_from_raw(speed_raw);
  s_dwell_ms = delay_ms_from_raw(delay_raw);
  s_ramp_ms = (static_cast<uint32_t>(fade_raw) * FADE_POT_FULL_MS) / ADC_FULL_SCALE;

  Serial.print("app: ");
  Serial.print(end_name(end));
  Serial.print(" LOW → PA0 raw=");
  Serial.print(speed_raw);
  Serial.print(" duty=");
  Serial.print(s_motion_duty);
  Serial.print("% | PA1 raw=");
  Serial.print(delay_raw);
  Serial.print(" rest=");
  Serial.print(s_dwell_ms);
  Serial.print(" ms | PA2 raw=");
  Serial.print(fade_raw);
  Serial.print(" fade=");
  Serial.print(s_ramp_ms);
  Serial.println(" ms");
  Serial.flush();

  if (s_ramp_ms == 0) {
    begin_rest_or_reverse();
    return;
  }
  s_ramping = true;
  s_ramp_start_ms = millis();
}

static void service_ramp()
{
  if (s_ramping) {
    const uint32_t elapsed = millis() - s_ramp_start_ms;
    if (elapsed >= s_ramp_ms) {
      s_ramping = false;
      Serial.println("app: fade done");
      begin_rest_or_reverse();
      return;
    }
    const uint8_t duty = static_cast<uint8_t>(
        (static_cast<uint32_t>(s_ramp_from_duty) * (s_ramp_ms - elapsed)) / s_ramp_ms);
    motor_drv8871_set_duty_percent(duty);
    return;
  }

  if (s_dwelling && (int32_t)(millis() - s_dwell_start_ms) >= (int32_t)s_dwell_ms) {
    s_dwelling = false;
    Serial.println("app: rest done → reverse at sampled PA0 duty");
    begin_kick(s_ramp_next_dir, false);
  }
}

static void on_hall_confirmed(HallEnd end)
{
  if (s_mode == MODE_RAMP_REVERSE) {
    start_ramp_then_reverse(end);
    return;
  }

  /* Mode 0 and reserved modes: one reverse, then stop on the other Hall. */
  if (!s_have_reverse) {
    MotorDir cur = motor_drv8871_get_dir();
    if (cur != MOTOR_DIR_FORWARD && cur != MOTOR_DIR_REVERSE) {
      return;
    }
    s_have_reverse = true;
    s_reverse_end = end;
    MotorDir next = (cur == MOTOR_DIR_FORWARD) ? MOTOR_DIR_REVERSE : MOTOR_DIR_FORWARD;
    Serial.print("app: first ");
    Serial.print(end_name(end));
    Serial.println(" LOW → reverse");
    Serial.flush();
    begin_kick(next, true);
    return;
  }

  if (end != s_reverse_end) {
    Serial.print("app: other ");
    Serial.print(end_name(end));
    Serial.println(" LOW → brake/stop");
    Serial.flush();
    finish_stop();
  }
}

static void seed_latches()
{
  /* A pin already LOW at start is the end we are leaving, not the first hit. */
  const HallEnd ends[2] = {HALL_END_A, HALL_END_B};
  for (int i = 0; i < 2; i++) {
    if (hall_sensor_is_detected(ends[i])) {
      s_low_since_ms[i] = millis();
      s_latched[i] = true;
      Serial.print("app: seed latch ");
      Serial.println(end_name(ends[i]));
    }
  }
}

static void service_halls()
{
  if (s_done) {
    motor_drv8871_set_dir(MOTOR_DIR_BRAKE);
    led_on(true);
    return;
  }

  disable_tim3_ch3_ch4();
  hall_sensor_reapply_pins();

  const HallEnd ends[2] = {HALL_END_A, HALL_END_B};
  const uint32_t now = millis();
  for (int i = 0; i < 2; i++) {
    if (hall_sensor_is_detected(ends[i])) {
      if (s_low_since_ms[i] == 0) {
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

void setup()
{
  pinMode(PC13, OUTPUT);
  led_on(false);

  Serial.begin(115200);
  delay(200);

  Serial.println();
  Serial.println("radar: DRV8871 (STM32 Bluepill)");
  Serial.println("image version : 1.9.7-bluepill");
  Serial.println("UART: USART1 PA9=TX PA10=RX @115200");
  Serial.println("first PB0/PB1 LOW → reverse | other pin LOW → stop");
  Serial.println("PA0-PA2 sampled when a reverse starts");
  Serial.print("compile time  : ");
  Serial.print(__DATE__);
  Serial.print(" ");
  Serial.println(__TIME__);
  Serial.flush();

  analogReadResolution(12);
  pinMode(PIN_SPEED_POT, INPUT_ANALOG);
  pinMode(PIN_DELAY_POT, INPUT_ANALOG);
  pinMode(PIN_FADE_POT, INPUT_ANALOG);
  motor_drv8871_init(PWM_FREQ_HZ, DEFAULT_DUTY_PERCENT);
  hall_sensor_init(HALL_ACTIVE_LOW, HALL_DEBOUNCE_MS, nullptr);
  disable_tim3_ch3_ch4();
  motor_drv8871_enable(true);
  log_pin_diag("app: after init");

  s_done = false;
  s_have_reverse = false;
  seed_latches();
  log_dip_mode();

  if (hall_sensor_is_detected(HALL_END_A) && hall_sensor_is_detected(HALL_END_B)) {
    Serial.println("app: both Hall LOW at boot → STOP");
    finish_stop();
    return;
  }

  begin_kick(choose_start_dir(), true);
  Serial.print("app: started (duty=");
  Serial.print(s_motion_duty);
  Serial.println("%)");
}

void loop()
{
  hall_sensor_poll();

  if (s_done) {
    led_on(true);
    motor_drv8871_set_dir(MOTOR_DIR_BRAKE);
    return;
  }

  if ((millis() % 500) < 250) {
    led_on(true);
  } else {
    led_on(false);
  }

  if (s_ramping || s_dwelling) {
    service_ramp();
  }

  service_halls();
}
