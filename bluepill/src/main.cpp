/**
 * STM32 Bluepill + DRV8871 + dual Hall
 *
 * Pinmap:
 *   DRV8871 IN1 -> PA6 (TIM3_CH1 PWM)
 *   DRV8871 IN2 -> PA7 (TIM3_CH2 PWM)
 *   First of PB0/PB1 to go LOW(GND) -> reverse direction
 *   The other pin LOW(GND)           -> brake and stay stopped
 *   UART TX/RX  -> PA9 / PA10 @ 115200
 *   PC13 LED    -> blink while running; solid ON after stop
 */

#include <Arduino.h>

#include "hall_sensor.h"
#include "motor_drv8871.h"

static const uint32_t PWM_FREQ_HZ = 20000;
static const uint8_t CRUISE_DUTY_PERCENT = 80;
static const uint8_t KICK_DUTY_PERCENT = 85;
static const uint32_t KICK_MS = 400;
static const uint32_t HALL_DEBOUNCE_MS = 20;
static const bool HALL_ACTIVE_LOW = true;
static const bool START_DIR_FORWARD = true;

static bool s_kicking = false;
static bool s_done = false;
static uint32_t s_kick_deadline_ms = 0;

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

static void begin_kick(MotorDir dir)
{
  motor_drv8871_set_duty_percent(KICK_DUTY_PERCENT);
  motor_drv8871_set_dir(dir);
  disable_tim3_ch3_ch4();
  hall_sensor_reapply_pins();
  s_kicking = true;
  s_kick_deadline_ms = millis() + KICK_MS;
  Serial.print("app: kick ");
  Serial.print(dir == MOTOR_DIR_FORWARD ? "FORWARD" : "REVERSE");
  Serial.print(" at ");
  Serial.print(KICK_DUTY_PERCENT);
  Serial.print("% for ");
  Serial.print(KICK_MS);
  Serial.println("ms");
  log_pin_diag("app: after kick");
  motor_drv8871_log_outputs("app: after kick");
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

static void on_hall_confirmed(HallEnd end)
{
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
    begin_kick(next);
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
  Serial.println("image version : 1.2.0-bluepill");
  Serial.println("UART: USART1 PA9=TX PA10=RX @115200");
  Serial.println("first PB0/PB1 LOW → reverse | other pin LOW → stop");
  Serial.print("compile time  : ");
  Serial.print(__DATE__);
  Serial.print(" ");
  Serial.println(__TIME__);
  Serial.flush();

  motor_drv8871_init(PWM_FREQ_HZ, CRUISE_DUTY_PERCENT);
  hall_sensor_init(HALL_ACTIVE_LOW, HALL_DEBOUNCE_MS, nullptr);
  disable_tim3_ch3_ch4();
  motor_drv8871_enable(true);
  log_pin_diag("app: after init");

  s_done = false;
  s_have_reverse = false;
  seed_latches();

  if (hall_sensor_is_detected(HALL_END_A) && hall_sensor_is_detected(HALL_END_B)) {
    Serial.println("app: both Hall LOW at boot → STOP");
    finish_stop();
    return;
  }

  begin_kick(choose_start_dir());
  Serial.print("app: started (cruise=");
  Serial.print(CRUISE_DUTY_PERCENT);
  Serial.print("%, kick=");
  Serial.print(KICK_MS);
  Serial.print("ms @ ");
  Serial.print(KICK_DUTY_PERCENT);
  Serial.println("%)");
}

void loop()
{
  static uint32_t s_hb_ms = 0;
  if ((millis() - s_hb_ms) >= 1000) {
    s_hb_ms = millis();
    Serial.print("hb ms=");
    Serial.print(s_hb_ms);
    Serial.print(" done=");
    Serial.print(s_done ? 1 : 0);
    Serial.print(" dir=");
    Serial.print((int)motor_drv8871_get_dir());
    Serial.print(" ");
    log_pin_diag("");
    motor_drv8871_log_outputs("   out");
  }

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

  if (s_kicking && (int32_t)(millis() - s_kick_deadline_ms) >= 0) {
    motor_drv8871_set_duty_percent(CRUISE_DUTY_PERCENT);
    disable_tim3_ch3_ch4();
    hall_sensor_reapply_pins();
    s_kicking = false;
    Serial.print("app: cruise ");
    Serial.print(CRUISE_DUTY_PERCENT);
    Serial.println("%");
    log_pin_diag("app: cruise");
  }

  service_halls();
}
