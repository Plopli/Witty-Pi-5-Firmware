#ifndef MOCK_PICO_STDIO_H
#define MOCK_PICO_STDIO_H

#include <stdbool.h>

void stdio_init_all(void);
void stdio_deinit_all(void);
void stdio_flush(void);

#endif
