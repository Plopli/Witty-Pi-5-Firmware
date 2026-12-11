#ifndef MOCK_HARDWARE_POWMAN_H
#define MOCK_HARDWARE_POWMAN_H

#include <stdbool.h>
#include <stdint.h>

#include "pico/types.h"

typedef uint32_t powman_power_state;

#define POWMAN_POWER_STATE_NONE            ((powman_power_state)0u)
#define POWMAN_POWER_DOMAIN_SWITCHED_CORE  0u
#define POWMAN_POWER_DOMAIN_XIP_CACHE      1u

typedef struct {
    uint32_t scratch[8];
    uint32_t boot[4];
    uint32_t last_swcore_pwrup;
} powman_hw_t;

extern powman_hw_t *const powman_hw;

void powman_timer_start(void);
uint64_t powman_timer_get_ms(void);
void powman_timer_set_ms(uint64_t time_ms);
void powman_set_debug_power_request_ignored(bool ignored);
powman_power_state powman_power_state_with_domain_on(powman_power_state state, uint domain);
void powman_enable_gpio_wakeup(uint gpio_wakeup_num, uint gpio, bool edge, bool high);
void powman_enable_alarm_wakeup_at_ms(uint64_t alarm_time_ms);
bool powman_configure_wakeup_state(powman_power_state sleep_state, powman_power_state wakeup_state);
int powman_set_power_state(powman_power_state state);

#endif
