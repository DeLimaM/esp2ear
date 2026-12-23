/* Logs and commands on the USB serial port. The last logs are kept until a terminal opens the port. */
#pragma once

void console_start(void);
void console_printf(const char *format, ...) __attribute__((format(printf, 1, 2)));
