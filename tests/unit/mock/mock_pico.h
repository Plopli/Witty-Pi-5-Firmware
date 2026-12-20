#ifndef MOCK_PICO_H
#define MOCK_PICO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pico/types.h"
#include "pico/time.h"

void mock_pico_reset(void);

/* ISR context & sleep guard */
void mock_pico_set_in_isr(bool in_isr);
bool mock_pico_is_in_isr(void);
bool mock_pico_are_irqs_disabled(void);
uint32_t mock_pico_get_irq_disable_count(void);
void mock_pico_fail_on_sleep_in_isr(bool enabled);
uint32_t mock_pico_get_sleep_in_isr_count(void);
uint64_t mock_pico_get_sleep_us_total(void);
uint64_t mock_pico_get_busy_wait_us_total(void);

/* Time & alarm scheduler */
void mock_pico_set_time_us(uint64_t time_us);
uint64_t mock_pico_get_time_us(void);
void mock_pico_advance_time_us(uint64_t delta_us);
void mock_pico_set_alarm_pool_full(bool full);
void mock_pico_set_alarm_return_zero(bool enabled);
bool mock_pico_last_alarm_added_with_irqs_disabled(void);
size_t mock_pico_active_alarm_count(void);

/* GPIO state */
void mock_pico_set_gpio_state(uint gpio, bool value);
bool mock_pico_get_gpio_state(uint gpio);

/* POWMAN state */
void mock_pico_set_powman_ms(uint64_t time_ms);
uint64_t mock_pico_get_powman_ms(void);
void mock_pico_set_powman_set_power_state_rc(int rc);
void mock_pico_set_powman_configure_valid(bool valid);

/* I2C raw byte FIFOs for slave handler tests */
void mock_pico_i2c_push_rx_byte(uint8_t byte);
size_t mock_pico_i2c_tx_count(void);
uint8_t mock_pico_i2c_pop_tx_byte(void);

#endif
