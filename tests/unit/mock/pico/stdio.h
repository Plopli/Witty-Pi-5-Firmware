#ifndef MOCK_PICO_STDIO_H
#define MOCK_PICO_STDIO_H

#include <stdbool.h>

typedef struct stdio_driver {
    int dummy;
} stdio_driver_t;

extern stdio_driver_t stdio_usb;

void stdio_init_all(void);
void stdio_deinit_all(void);
void stdio_flush(void);
void stdio_set_driver_enabled(stdio_driver_t *driver, bool enabled);

#endif
