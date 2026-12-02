#pragma once

#include <stdint.h>

void log_init(void);
void uart_log(const char *fmt, ...);
