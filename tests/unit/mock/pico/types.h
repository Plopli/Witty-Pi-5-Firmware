#ifndef MOCK_PICO_TYPES_H
#define MOCK_PICO_TYPES_H

#include <stdint.h>

typedef unsigned int uint;

typedef struct {
    uint64_t _private_us_since_boot;
} absolute_time_t;

#endif
