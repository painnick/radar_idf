#pragma once

#include <stdbool.h>
#include <stdint.h>

/* 1.3 inch 128x64 I2C panel. The module's SCK pin is SCL. */
bool oled_sh1106_init(void);
uint8_t oled_sh1106_address(void);
bool oled_sh1106_set_on(bool on);
void oled_sh1106_clear(void);
void oled_sh1106_text(uint8_t page, const char *text);
void oled_sh1106_text_y(uint8_t y, const char *text);
void oled_sh1106_hline(uint8_t y);
/* Draws a 1-px horizontal line across the bottom pixel row of a page. */
void oled_sh1106_underline(uint8_t page);
bool oled_sh1106_flush(void);
