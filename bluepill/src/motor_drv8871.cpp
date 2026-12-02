#include "motor_drv8871.h"

#include <Arduino.h>

/* Agreed pinmap: IN1=PA6 (TIM3_CH1), IN2=PA7 (TIM3_CH2) */
static const int PIN_IN1 = PA6;
static const int PIN_IN2 = PA7;

static HardwareTimer *s_tim = nullptr;
static MotorDir s_dir = MOTOR_DIR_STOP;
static uint8_t s_speed_percent = 80;
static uint32_t s_pwm_freq_hz = 20000;
static bool s_ready = false;
static int s_pwm_pin = -1; /* pin currently driven by timer PWM, or -1 */

static void gpio_level(int pin, int level)
{
  pinMode(pin, OUTPUT);
  digitalWrite(pin, level ? HIGH : LOW);
}

static void release_pwm_channels()
{
  /* Do not call pause()/pauseChannel(): that path wedges setPWM() on the
   * next direction change and stops UART. Drop CH1/CH2 and forget the mode
   * so the next setPWM rebinds the pin. A channel left in PWM mode is
   * started again by resume(), and HAL ignores the start once it is busy. */
  __HAL_RCC_TIM3_CLK_ENABLE();
  if (s_tim != nullptr) {
    /* PWM_Start leaves the channel BUSY. The next Start then refuses to
     * enable it, so the return trip (second Hall) never drives the pin. */
    HAL_TIM_PWM_Stop(s_tim->getHandle(), TIM_CHANNEL_1);
    HAL_TIM_PWM_Stop(s_tim->getHandle(), TIM_CHANNEL_2);
    s_tim->setMode(1, TIMER_OUTPUT_DISABLED);
    s_tim->setMode(2, TIMER_OUTPUT_DISABLED);
  }
  CLEAR_BIT(TIM3->CCER, TIM_CCER_CC1E | TIM_CCER_CC2E);
  s_pwm_pin = -1;
}

static void write_duty(uint32_t channel, uint8_t duty_percent)
{
  const uint32_t arr = TIM3->ARR;
  const uint32_t ccr = ((arr + 1U) * duty_percent) / 100U;
  if (channel == 1U) {
    TIM3->CCR1 = ccr;
  } else {
    TIM3->CCR2 = ccr;
  }
  /* Do not set EGR.UG here. Doing that on every fade step resets the
   * counter, so a still-high compare keeps the pin on and the motor surges. */
}

static void force_out(uint16_t pin, GPIO_PinState state)
{
  __HAL_RCC_GPIOA_CLK_ENABLE();
  GPIO_InitTypeDef gpio = {};
  gpio.Pin = pin;
  gpio.Mode = GPIO_MODE_OUTPUT_PP;
  gpio.Pull = GPIO_NOPULL;
  gpio.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOA, &gpio);
  HAL_GPIO_WritePin(GPIOA, pin, state);
}

static void apply_brake()
{
  release_pwm_channels();
  LL_TIM_DisableCounter(TIM3);
  /* Table 1 brake: IN1=1, IN2=1. Do not leave PA6 in TIM3 AF. */
  force_out(GPIO_PIN_6, GPIO_PIN_SET);
  force_out(GPIO_PIN_7, GPIO_PIN_SET);
}

static void wake_chip()
{
  /* After (0,0) sleep: need IN high, then wait tON (~50 µs). Use 1 ms margin. */
  gpio_level(PIN_IN1, HIGH);
  gpio_level(PIN_IN2, HIGH);
  delay(1);
}

static void apply_pwm(int pwm_pin, int other_pin, int other_level, uint8_t duty_percent)
{
  if (duty_percent > 100) {
    duty_percent = 100;
  }
  if (duty_percent < 1) {
    duty_percent = 1;
  }

  wake_chip();
  gpio_level(other_pin, other_level);

  const uint32_t ch = (pwm_pin == PIN_IN1) ? 1 : 2; /* TIM3_CH1 / TIM3_CH2 */

  if (s_pwm_pin != pwm_pin) {
    release_pwm_channels();
    /* PA7's default TIM map is TIM1_CH1N. setPWM(2, PA7) then calls
     * Error_Handler() and the main loop never runs again, so later PB0/PB1
     * edges produce no UART. PA_7_ALT1 is TIM3_CH2. */
    const PinName tim_pin = (pwm_pin == PIN_IN2) ? PA_7_ALT1 : PA_6;
    s_tim->setPWM(ch, tim_pin, s_pwm_freq_hz, duty_percent);
    write_duty(ch, duty_percent);
    s_tim->resume();
    s_pwm_pin = pwm_pin;
  } else {
    s_tim->setCaptureCompare(ch, duty_percent, PERCENT_COMPARE_FORMAT);
    write_duty(ch, duty_percent);
    s_tim->resume();
  }

  /* Disable TIM3 CH3/CH4 so PB0/PB1 stay GPIO inputs for Hall. */
  CLEAR_BIT(TIM3->CCER, TIM_CCER_CC3E | TIM_CCER_CC4E);
  __HAL_RCC_GPIOB_CLK_ENABLE();
  GPIO_InitTypeDef gpio = {};
  gpio.Pin = GPIO_PIN_0 | GPIO_PIN_1;
  gpio.Mode = GPIO_MODE_INPUT;
  gpio.Pull = GPIO_PULLUP;
  gpio.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &gpio);
}

void motor_drv8871_init(uint32_t pwm_freq_hz, uint8_t cruise_percent)
{
  s_pwm_freq_hz = pwm_freq_hz;
  s_speed_percent = cruise_percent;
  s_dir = MOTOR_DIR_STOP;
  s_pwm_pin = -1;

  s_tim = new HardwareTimer(TIM3);
  /* Idle = BRAKE (1,1), never COAST (0,0) — avoids sleep. */
  apply_brake();
  s_ready = true;

  Serial.print("drv8871: init IN1=PA6 IN2=PA7 freq=");
  Serial.print(s_pwm_freq_hz);
  Serial.print("Hz cruise=");
  Serial.print(s_speed_percent);
  Serial.println("%");
}

void motor_drv8871_enable(bool enable)
{
  if (!s_ready) {
    return;
  }
  if (enable) {
    wake_chip();
    apply_brake();
    Serial.println("drv8871: enabled");
  } else {
    apply_brake();
    s_dir = MOTOR_DIR_STOP;
    Serial.println("drv8871: disabled (brake)");
  }
}

void motor_drv8871_set_dir(MotorDir dir)
{
  if (!s_ready) {
    return;
  }

  switch (dir) {
  case MOTOR_DIR_FORWARD:
    apply_pwm(PIN_IN1, PIN_IN2, LOW, s_speed_percent);
    break;
  case MOTOR_DIR_REVERSE:
    apply_pwm(PIN_IN2, PIN_IN1, LOW, s_speed_percent);
    break;
  case MOTOR_DIR_BRAKE:
    apply_brake();
    break;
  case MOTOR_DIR_STOP:
  default:
    apply_brake();
    dir = MOTOR_DIR_STOP;
    break;
  }
  s_dir = dir;
}

void motor_drv8871_set_duty_percent(uint8_t duty_percent)
{
  if (duty_percent > 100) {
    duty_percent = 100;
  }
  s_speed_percent = duty_percent;

  if (s_ready && s_pwm_pin >= 0 &&
      (s_dir == MOTOR_DIR_FORWARD || s_dir == MOTOR_DIR_REVERSE)) {
    const uint32_t ch = (s_pwm_pin == PIN_IN1) ? 1 : 2;
    /* Preload updates on the next PWM period. No counter reset. */
    s_tim->setCaptureCompare(ch, duty_percent, PERCENT_COMPARE_FORMAT);
  }
}

uint8_t motor_drv8871_get_duty_percent()
{
  return s_speed_percent;
}

MotorDir motor_drv8871_get_dir()
{
  return s_dir;
}

static char mode_char(uint32_t nibble)
{
  /* STM32F1 CRL/CRH: CNF[1:0] MODE[1:0]. AF PP is CNF=10. */
  const uint32_t cnf = (nibble >> 2) & 0x3;
  const uint32_t mode = nibble & 0x3;
  if (mode == 0) {
    return 'I';
  }
  return (cnf == 2) ? 'A' : 'G'; /* A=timer AF, G=GPIO out */
}

void motor_drv8871_log_outputs(const char *tag)
{
  const uint32_t crl = GPIOA->CRL;
  const uint32_t idr = GPIOA->IDR;
  const uint32_t odr = GPIOA->ODR;
  const uint32_t n6 = (crl >> 24) & 0xF;
  const uint32_t n7 = (crl >> 28) & 0xF;
  Serial.print(tag);
  Serial.print(" PA6=");
  Serial.print((idr & GPIO_PIN_6) ? "ON" : "OFF");
  Serial.print(" mode=");
  Serial.print(mode_char(n6));
  Serial.print(" PA7=");
  Serial.print((idr & GPIO_PIN_7) ? "ON" : "OFF");
  Serial.print(" mode=");
  Serial.print(mode_char(n7));
  Serial.print(" ODR67=");
  Serial.print((odr & GPIO_PIN_6) ? 1 : 0);
  Serial.print((odr & GPIO_PIN_7) ? 1 : 0);
  Serial.print(" CC1=");
  Serial.print((TIM3->CCER & TIM_CCER_CC1E) ? 1 : 0);
  Serial.print(" CC2=");
  Serial.print((TIM3->CCER & TIM_CCER_CC2E) ? 1 : 0);
  Serial.print(" CEN=");
  Serial.print((TIM3->CR1 & TIM_CR1_CEN) ? 1 : 0);
  Serial.print(" CCR1=");
  Serial.print(TIM3->CCR1);
  Serial.print(" CCR2=");
  Serial.print(TIM3->CCR2);
  Serial.print(" ARR=");
  Serial.println(TIM3->ARR);
}