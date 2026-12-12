#ifndef MOCK_PICO_TYPES_H
#define MOCK_PICO_TYPES_H

#include <stdint.h>

typedef unsigned int uint;

typedef struct {
    uint64_t _private_us_since_boot;
} absolute_time_t;

#ifndef __no_inline_not_in_flash_func
#define __no_inline_not_in_flash_func(func_name) func_name
#endif

static inline void hw_write_masked(volatile uint32_t *addr, uint32_t values, uint32_t write_mask) {
    *addr = (*addr & ~write_mask) | (values & write_mask);
}

#endif
