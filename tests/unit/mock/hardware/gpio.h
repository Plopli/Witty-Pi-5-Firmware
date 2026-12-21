#ifndef MOCK_HARDWARE_GPIO_H
#define MOCK_HARDWARE_GPIO_H

#include <stdbool.h>
#include <stdint.h>

#include "pico/types.h"

#define GPIO_IN  0
#define GPIO_OUT 1

enum gpio_function_rp2350 {
    GPIO_FUNC_I2C = 3,
    GPIO_FUNC_SIO = 5,
};

enum gpio_irq_level {
    GPIO_IRQ_EDGE_FALL = 0x4u,
    GPIO_IRQ_EDGE_RISE = 0x8u,
};

typedef void (*gpio_irq_callback_t)(uint gpio, uint32_t event_mask);

void gpio_init(uint gpio);
void gpio_set_dir(uint gpio, bool out);
void gpio_put(uint gpio, bool value);
bool gpio_get(uint gpio);
bool gpio_get_out_level(uint gpio);
void gpio_pull_up(uint gpio);
void gpio_disable_pulls(uint gpio);
void gpio_set_input_enabled(uint gpio, bool enabled);
void gpio_set_function(uint gpio, enum gpio_function_rp2350 fn);
void gpio_set_irq_callback(gpio_irq_callback_t callback);
void gpio_set_irq_enabled(uint gpio, uint32_t event_mask, bool enabled);

#endif
