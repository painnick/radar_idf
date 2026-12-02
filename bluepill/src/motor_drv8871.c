#include "motor_drv8871.h"

#include "log.h"
#include "stm32f1xx_hal.h"

/* IN1 = PA6 TIM3_CH1, IN2 = PA7 TIM3_CH2. F1 alternate function is the
 * timer that owns the pin, so PA7 is TIM3_CH2 as long as TIM1 is unused. */
static MotorDir s_dir = MOTOR_DIR_STOP;
static uint8_t s_speed_percent = 80;
static uint32_t s_pwm_freq_hz = 20000;
static bool s_ready = false;
static uint8_t s_pwm_ch = 0; /* 1 = PA6, 2 = PA7, 0 = GPIO brake */

static uint32_t timer_clock_hz(void)
{
  uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();
  if ((RCC->CFGR & RCC_CFGR_PPRE1) != RCC_CFGR_PPRE1_DIV1) {
    return pclk1 * 2U;
  }
  return pclk1;
}

static void pin_gpio(uint16_t pin, GPIO_PinState state)
{
  GPIO_InitTypeDef gpio = {0};
  gpio.Pin = pin;
  gpio.Mode = GPIO_MODE_OUTPUT_PP;
  gpio.Pull = GPIO_NOPULL;
  gpio.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOA, &gpio);
  HAL_GPIO_WritePin(GPIOA, pin, state);
}

static void pin_af(uint16_t pin)
{
  GPIO_InitTypeDef gpio = {0};
  gpio.Pin = pin;
  gpio.Mode = GPIO_MODE_AF_PP;
  gpio.Pull = GPIO_NOPULL;
  gpio.Speed = GPIO_SPEED_FREQ_HIGH;
  HAL_GPIO_Init(GPIOA, &gpio);
}

static void write_ccr(uint8_t channel, uint8_t duty_percent)
{
  uint32_t ccr = ((TIM3->ARR + 1U) * duty_percent) / 100U;
  if (channel == 1U) {
    TIM3->CCR1 = ccr;
  } else {
    TIM3->CCR2 = ccr;
  }
}

static void release_pwm(void)
{
  TIM3->CCER &= ~(TIM_CCER_CC1E | TIM_CCER_CC2E | TIM_CCER_CC3E | TIM_CCER_CC4E);
  TIM3->CR1 &= ~TIM_CR1_CEN;
  pin_gpio(GPIO_PIN_6, GPIO_PIN_SET);
  pin_gpio(GPIO_PIN_7, GPIO_PIN_SET);
  s_pwm_ch = 0;
}

static void wake_chip(void)
{
  pin_gpio(GPIO_PIN_6, GPIO_PIN_SET);
  pin_gpio(GPIO_PIN_7, GPIO_PIN_SET);
  HAL_Delay(1);
}

static void apply_pwm(uint8_t channel, uint8_t duty_percent)
{
  if (duty_percent > 100U) {
    duty_percent = 100U;
  }
  if (duty_percent < 1U) {
    duty_percent = 1U;
  }

  wake_chip();
  if (channel == 1U) {
    pin_gpio(GPIO_PIN_7, GPIO_PIN_RESET);
    pin_af(GPIO_PIN_6);
    write_ccr(1U, duty_percent);
    TIM3->CCER = (TIM3->CCER & ~(TIM_CCER_CC2E | TIM_CCER_CC3E | TIM_CCER_CC4E)) | TIM_CCER_CC1E;
  } else {
    pin_gpio(GPIO_PIN_6, GPIO_PIN_RESET);
    pin_af(GPIO_PIN_7);
    write_ccr(2U, duty_percent);
    TIM3->CCER = (TIM3->CCER & ~(TIM_CCER_CC1E | TIM_CCER_CC3E | TIM_CCER_CC4E)) | TIM_CCER_CC2E;
  }
  TIM3->CR1 |= TIM_CR1_CEN;
  s_pwm_ch = channel;
}

void motor_drv8871_init(uint32_t pwm_freq_hz, uint8_t cruise_percent)
{
  uint32_t ticks;

  s_pwm_freq_hz = pwm_freq_hz;
  s_speed_percent = cruise_percent;
  s_dir = MOTOR_DIR_STOP;
  s_pwm_ch = 0;

  __HAL_RCC_TIM3_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();

  ticks = timer_clock_hz() / pwm_freq_hz;
  if (ticks < 2U) {
    ticks = 2U;
  }
  TIM3->PSC = 0;
  TIM3->ARR = ticks - 1U;
  TIM3->CCMR1 = (6U << TIM_CCMR1_OC1M_Pos) | TIM_CCMR1_OC1PE |
                (6U << TIM_CCMR1_OC2M_Pos) | TIM_CCMR1_OC2PE;
  TIM3->CCER = 0;
  TIM3->CR1 = TIM_CR1_ARPE;
  TIM3->EGR = TIM_EGR_UG;

  release_pwm();
  s_ready = true;
  uart_log("drv8871: init IN1=PA6 IN2=PA7 freq=%luHz cruise=%u%%\r\n",
       (unsigned long)s_pwm_freq_hz, s_speed_percent);
}

void motor_drv8871_enable(bool enable)
{
  if (!s_ready) {
    return;
  }
  if (enable) {
    wake_chip();
    release_pwm();
    uart_log("drv8871: enabled\r\n");
  } else {
    release_pwm();
    s_dir = MOTOR_DIR_STOP;
    uart_log("drv8871: disabled (brake)\r\n");
  }
}

void motor_drv8871_set_dir(MotorDir dir)
{
  if (!s_ready) {
    return;
  }
  switch (dir) {
  case MOTOR_DIR_FORWARD:
    apply_pwm(1U, s_speed_percent);
    break;
  case MOTOR_DIR_REVERSE:
    apply_pwm(2U, s_speed_percent);
    break;
  case MOTOR_DIR_BRAKE:
  case MOTOR_DIR_STOP:
  default:
    release_pwm();
    dir = (dir == MOTOR_DIR_BRAKE) ? MOTOR_DIR_BRAKE : MOTOR_DIR_STOP;
    break;
  }
  s_dir = dir;
}

void motor_drv8871_set_duty_percent(uint8_t duty_percent)
{
  if (duty_percent > 100U) {
    duty_percent = 100U;
  }
  s_speed_percent = duty_percent;
  if (s_ready && s_pwm_ch != 0 &&
      (s_dir == MOTOR_DIR_FORWARD || s_dir == MOTOR_DIR_REVERSE)) {
    /* Preload updates on the next period. Do not generate UG. */
    write_ccr(s_pwm_ch, duty_percent);
  }
}

uint8_t motor_drv8871_get_duty_percent(void)
{
  return s_speed_percent;
}

MotorDir motor_drv8871_get_dir(void)
{
  return s_dir;
}

static char mode_char(uint32_t nibble)
{
  uint32_t cnf = (nibble >> 2) & 0x3U;
  uint32_t mode = nibble & 0x3U;
  if (mode == 0U) {
    return 'I';
  }
  return (cnf == 2U) ? 'A' : 'G';
}

void motor_drv8871_log_outputs(const char *tag)
{
  uint32_t crl = GPIOA->CRL;
  uint32_t idr = GPIOA->IDR;
  uint32_t odr = GPIOA->ODR;
  uint32_t n6 = (crl >> 24) & 0xFU;
  uint32_t n7 = (crl >> 28) & 0xFU;
  uart_log("%s PA6=%s mode=%c PA7=%s mode=%c ODR67=%u%u CC1=%u CC2=%u CEN=%u CCR1=%lu CCR2=%lu ARR=%lu\r\n",
       tag,
       (idr & GPIO_PIN_6) ? "ON" : "OFF", mode_char(n6),
       (idr & GPIO_PIN_7) ? "ON" : "OFF", mode_char(n7),
       (odr & GPIO_PIN_6) ? 1U : 0U, (odr & GPIO_PIN_7) ? 1U : 0U,
       (TIM3->CCER & TIM_CCER_CC1E) ? 1U : 0U,
       (TIM3->CCER & TIM_CCER_CC2E) ? 1U : 0U,
       (TIM3->CR1 & TIM_CR1_CEN) ? 1U : 0U,
       (unsigned long)TIM3->CCR1, (unsigned long)TIM3->CCR2,
       (unsigned long)TIM3->ARR);
}
