#include "log.h"

#include "stm32f1xx_hal.h"

#include <stdarg.h>
#include <stdio.h>

static UART_HandleTypeDef s_huart;

void log_init(void)
{
  __HAL_RCC_USART1_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();

  GPIO_InitTypeDef gpio = {0};
  gpio.Pin = GPIO_PIN_9;
  gpio.Mode = GPIO_MODE_AF_PP;
  gpio.Speed = GPIO_SPEED_FREQ_HIGH;
  HAL_GPIO_Init(GPIOA, &gpio);

  gpio.Pin = GPIO_PIN_10;
  gpio.Mode = GPIO_MODE_INPUT;
  gpio.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(GPIOA, &gpio);

  s_huart.Instance = USART1;
  s_huart.Init.BaudRate = 115200;
  s_huart.Init.WordLength = UART_WORDLENGTH_8B;
  s_huart.Init.StopBits = UART_STOPBITS_1;
  s_huart.Init.Parity = UART_PARITY_NONE;
  s_huart.Init.Mode = UART_MODE_TX_RX;
  s_huart.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  s_huart.Init.OverSampling = UART_OVERSAMPLING_16;
  HAL_UART_Init(&s_huart);
}

void uart_log(const char *fmt, ...)
{
  char buf[192];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (n <= 0) {
    return;
  }
  if (n > (int)sizeof buf) {
    n = (int)sizeof buf;
  }
  HAL_UART_Transmit(&s_huart, (uint8_t *)buf, (uint16_t)n, 200);
}
