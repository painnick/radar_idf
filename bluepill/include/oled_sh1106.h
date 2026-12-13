#pragma once

#include <stdbool.h>
#include <stdint.h>

/* 1.3 inch 128x64 I2C panel. The module's SCK pin is SCL. */
bool oled_sh1106_init(void);
uint8_t oled_sh1106_address(void);
bool oled_sh1106_set_on(bool on);
void oled_sh1106_clear(void);
void oled_sh1106_text(uint8_t page, const char *text);
bool oled_sh1106_flush(void);
