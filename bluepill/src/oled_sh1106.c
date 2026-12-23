#include "oled_sh1106.h"

#include "log.h"
#include "stm32f1xx_hal.h"

#include <string.h>

#define OLED_W 128
#define OLED_PAGES 8
/* SH1106 maps the 128 px glass to RAM columns 2..129. */
#define OLED_COL_OFFSET 2U
#define OLED_CMD 0x00U
#define OLED_DATA 0x40U

/* 6x8 glyphs, bit 0 at the top. One blank column of spacing. */
static const uint8_t FONT6[] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* space */
    0x3E, 0x51, 0x49, 0x45, 0x3E, 0x00, /* 0 */
    0x00, 0x42, 0x7F, 0x40, 0x00, 0x00, /* 1 */
    0x62, 0x51, 0x49, 0x49, 0x46, 0x00, /* 2 */
    0x22, 0x41, 0x49, 0x49, 0x36, 0x00, /* 3 */
    0x18, 0x14, 0x12, 0x7F, 0x10, 0x00, /* 4 */
    0x27, 0x45, 0x45, 0x45, 0x39, 0x00, /* 5 */
    0x3E, 0x49, 0x49, 0x49, 0x30, 0x00, /* 6 */
    0x01, 0x71, 0x09, 0x05, 0x03, 0x00, /* 7 */
    0x36, 0x49, 0x49, 0x49, 0x36, 0x00, /* 8 */
    0x06, 0x49, 0x49, 0x49, 0x3E, 0x00, /* 9 */
    0x7E, 0x09, 0x09, 0x09, 0x7E, 0x00, /* A */
    0x3E, 0x41, 0x41, 0x41, 0x22, 0x00, /* C */
    0x7F, 0x41, 0x41, 0x41, 0x3E, 0x00, /* D */
    0x7F, 0x09, 0x09, 0x09, 0x01, 0x00, /* F */
    0x7F, 0x02, 0x04, 0x02, 0x7F, 0x00, /* M */
    0x7F, 0x04, 0x08, 0x10, 0x7F, 0x00, /* N */
    0x7F, 0x09, 0x09, 0x09, 0x06, 0x00, /* P */
    0x26, 0x49, 0x49, 0x49, 0x32, 0x00, /* S */
    0x20, 0x54, 0x54, 0x54, 0x78, 0x00, /* a */
    0x38, 0x44, 0x44, 0x44, 0x7F, 0x00, /* d */
    0x38, 0x54, 0x54, 0x54, 0x18, 0x00, /* e */
    0x00, 0x44, 0x7D, 0x40, 0x00, 0x00, /* i */
    0x00, 0x41, 0x7F, 0x40, 0x00, 0x00, /* l */
    0x38, 0x44, 0x44, 0x44, 0x38, 0x00, /* o */
    0x7C, 0x24, 0x24, 0x24, 0x18, 0x00, /* p */
    0x0C, 0x50, 0x50, 0x50, 0x3C, 0x00, /* y */
    0x24, 0x4A, 0x4A, 0x4A, 0x30, 0x00, /* s */
    0x7C, 0x08, 0x04, 0x04, 0x08, 0x00, /* r */
    0x04, 0x3F, 0x44, 0x40, 0x20, 0x00, /* t */
    0x3C, 0x40, 0x40, 0x20, 0x7C, 0x00, /* u */
    0x43, 0x28, 0x14, 0x02, 0x61, 0x00, /* % */
    0x00, 0x60, 0x60, 0x00, 0x00, 0x00, /* . */
    0x00, 0x80, 0x60, 0x00, 0x00, 0x00, /* , */
};
static const char FONT_MAP[] = " 0123456789ACDFMNPSadeilopysrtu%.,";

static I2C_HandleTypeDef s_i2c;
static HAL_StatusTypeDef s_last;
static uint8_t s_addr7;
static uint8_t s_fb[OLED_W * OLED_PAGES];

static const uint8_t *glyph(char ch)
{
  const char *found = strchr(FONT_MAP, ch);
  if (found == NULL) {
    return FONT6;
  }
  return &FONT6[(size_t)(found - FONT_MAP) * 6U];
}

static void i2c_gpio_od(uint32_t mode)
{
  GPIO_InitTypeDef gpio = {0};
  gpio.Pin = GPIO_PIN_6 | GPIO_PIN_7;
  gpio.Mode = mode;
  gpio.Pull = GPIO_PULLUP;
  gpio.Speed = GPIO_SPEED_FREQ_HIGH;
  HAL_GPIO_Init(GPIOB, &gpio);
}

static void bus_recover(void)
{
  i2c_gpio_od(GPIO_MODE_OUTPUT_OD);
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6 | GPIO_PIN_7, GPIO_PIN_SET);
  for (int i = 0; i < 9; i++) {
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_RESET);
    HAL_Delay(1);
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_SET);
    HAL_Delay(1);
  }
  /* STOP so a slave releases SDA. A stuck BUSY flag otherwise blocks HAL. */
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_7, GPIO_PIN_RESET);
  HAL_Delay(1);
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_SET);
  HAL_Delay(1);
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_7, GPIO_PIN_SET);
  HAL_Delay(1);
}

static bool i2c_write(const uint8_t *bytes, uint16_t len)
{
  s_last = HAL_I2C_Master_Transmit(&s_i2c, (uint16_t)(s_addr7 << 1), (uint8_t *)bytes, len, 10);
  return s_last == HAL_OK;
}

static bool write_prefixed(uint8_t prefix, const uint8_t *payload, uint16_t len)
{
  uint8_t buf[1 + 128];
  if (len > 128U) {
    return false;
  }
  buf[0] = prefix;
  memcpy(buf + 1, payload, len);
  return i2c_write(buf, (uint16_t)(len + 1U));
}

static bool i2c_hw(uint32_t hz)
{
  bus_recover();
  __HAL_RCC_I2C1_CLK_ENABLE();
  i2c_gpio_od(GPIO_MODE_AF_OD);
  if (s_i2c.Instance == I2C1) {
    (void)HAL_I2C_DeInit(&s_i2c);
  }
  s_i2c.Instance = I2C1;
  s_i2c.Init.ClockSpeed = hz;
  s_i2c.Init.DutyCycle = I2C_DUTYCYCLE_2;
  s_i2c.Init.OwnAddress1 = 0;
  s_i2c.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  s_i2c.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  s_i2c.Init.OwnAddress2 = 0;
  s_i2c.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  s_i2c.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  return HAL_I2C_Init(&s_i2c) == HAL_OK;
}

static bool cmd_raw(const uint8_t *payload, uint16_t len)
{
  uint8_t buf[4];
  if (len > 3U) {
    return false;
  }
  buf[0] = OLED_CMD;
  memcpy(buf + 1, payload, len);
  return i2c_write(buf, (uint16_t)(len + 1U));
}

static bool cmd1(uint8_t command)
{
  return cmd_raw(&command, 1);
}

static bool cmd2(uint8_t command, uint8_t arg)
{
  uint8_t payload[2] = {command, arg};
  return cmd_raw(payload, 2);
}

static bool panel_on(void)
{
  /* Each command is its own transfer. A long Co=0 stream is easy for a
   * clone to drop, which leaves the panel in the reset state (display off). */
  if (!cmd1(0xAE) || !cmd2(0xD5, 0x80) || !cmd2(0xA8, 0x3F) || !cmd2(0xD3, 0x00) || !cmd1(0x40)) {
    return false;
  }
  if (!cmd2(0x8D, 0x14) || !cmd2(0xAD, 0x8B)) {
    return false;
  }
  if (!cmd1(0xA1) || !cmd1(0xC8) || !cmd2(0xDA, 0x12) || !cmd2(0x81, 0xFF)) {
    return false;
  }
  if (!cmd2(0xD9, 0xF1) || !cmd2(0xDB, 0x40) || !cmd1(0xA4) || !cmd1(0xA6)) {
    return false;
  }
  HAL_Delay(10);
  return cmd1(0xAF);
}

bool oled_sh1106_init(void)
{
  static const uint32_t speeds[] = {400000U, 100000U};
  static const uint8_t addrs[] = {0x3C, 0x3D};

  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_I2C1_CLK_ENABLE();

  for (unsigned s = 0; s < 2U; s++) {
    for (unsigned a = 0; a < 2U; a++) {
      if (!i2c_hw(speeds[s])) {
        continue;
      }
      s_addr7 = addrs[a];
      if (!panel_on()) {
        continue;
      }
      oled_sh1106_clear();
      if (oled_sh1106_flush()) {
        return true;
      }
    }
  }
  {
    uint32_t idr = GPIOB->IDR;
    uart_log("oled: no ack hal=%d err=0x%08lx SCL=%u SDA=%u\r\n", (int)s_last,
             (unsigned long)s_i2c.ErrorCode, (idr & GPIO_PIN_6) ? 1U : 0U,
             (idr & GPIO_PIN_7) ? 1U : 0U);
    if (i2c_hw(100000U)) {
      uart_log("oled: scan");
      for (uint8_t addr = 0x08; addr < 0x78; addr++) {
        uint8_t probe[2] = {OLED_CMD, 0xAE};
        s_addr7 = addr;
        if (i2c_write(probe, 2)) {
          uart_log(" 0x%02X", addr);
        } else if (s_last != HAL_ERROR) {
          (void)i2c_hw(100000U);
        }
      }
      uart_log("\r\n");
    }
  }
  return false;
}

uint8_t oled_sh1106_address(void)
{
  return s_addr7;
}

bool oled_sh1106_set_on(bool on)
{
  return cmd1(on ? 0xAFU : 0xAEU);
}

void oled_sh1106_clear(void)
{
  memset(s_fb, 0, sizeof s_fb);
}

void oled_sh1106_text(uint8_t page, const char *text)
{
  uint8_t x = 0;
  if (page >= OLED_PAGES || text == NULL) {
    return;
  }
  while (*text != '\0' && (uint8_t)(x + 6U) <= OLED_W) {
    memcpy(&s_fb[(uint16_t)page * OLED_W + x], glyph(*text), 6);
    x = (uint8_t)(x + 6U);
    text++;
  }
}

void oled_sh1106_text_y(uint8_t y, const char *text)
{
  uint8_t x = 0;
  uint8_t page;
  uint8_t shift;
  if (y >= (OLED_PAGES * 8U) || text == NULL) {
    return;
  }
  page = y / 8U;
  shift = y % 8U;
  while (*text != '\0' && (uint8_t)(x + 6U) <= OLED_W) {
    const uint8_t *g = glyph(*text);
    for (uint8_t c = 0; c < 6U; c++) {
      uint8_t b = g[c];
      s_fb[(uint16_t)page * OLED_W + x + c] |= (uint8_t)(b << shift);
      if (shift != 0U && (uint8_t)(page + 1U) < OLED_PAGES) {
        s_fb[(uint16_t)(page + 1U) * OLED_W + x + c] |= (uint8_t)(b >> (8U - shift));
      }
    }
    x = (uint8_t)(x + 6U);
    text++;
  }
}

void oled_sh1106_hline(uint8_t y)
{
  uint8_t page;
  uint8_t mask;
  if (y >= (OLED_PAGES * 8U)) {
    return;
  }
  page = y / 8U;
  mask = (uint8_t)(1U << (y % 8U));
  for (uint8_t x = 0; x < OLED_W; x++) {
    s_fb[(uint16_t)page * OLED_W + x] |= mask;
  }
}

void oled_sh1106_underline(uint8_t page)
{
  if (page >= OLED_PAGES) {
    return;
  }
  /* Bit 7 is the page's bottom row; glyphs use bits 0..6. OR it in so the
   * text already drawn on this page is kept. */
  for (uint8_t x = 0; x < OLED_W; x++) {
    s_fb[(uint16_t)page * OLED_W + x] |= 0x80U;
  }
}

bool oled_sh1106_flush(void)
{
  for (uint8_t page = 0; page < OLED_PAGES; page++) {
    uint8_t col = OLED_COL_OFFSET;
    uint8_t addr[3];
    addr[0] = (uint8_t)(0xB0U | page);
    addr[1] = (uint8_t)(col & 0x0FU);
    addr[2] = (uint8_t)(0x10U | (col >> 4));
    if (!write_prefixed(OLED_CMD, addr, 3)) {
      return false;
    }
    if (!write_prefixed(OLED_DATA, &s_fb[(uint16_t)page * OLED_W], OLED_W)) {
      return false;
    }
  }
  return true;
}
