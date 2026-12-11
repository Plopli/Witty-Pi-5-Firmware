#ifndef MOCK_HARDWARE_TIMER_H
#define MOCK_HARDWARE_TIMER_H

#include <stdint.h>

uint64_t time_us_64(void);
void busy_wait_us(uint64_t delay_us);
void busy_wait_us_32(uint32_t delay_us);
void busy_wait_ms(uint32_t delay_ms);

#endif
