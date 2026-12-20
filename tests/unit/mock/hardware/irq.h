#ifndef MOCK_HARDWARE_IRQ_H
#define MOCK_HARDWARE_IRQ_H

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#include "pico/types.h"

#ifndef __isr
#define __isr
#endif

#ifndef __not_in_flash_func
#define __not_in_flash_func(func_name) func_name
#endif

#define VTABLE_FIRST_IRQ 16u
#define I2C0_IRQ         36u
#define I2C1_IRQ         37u

typedef void (*irq_handler_t)(void);

uint __get_current_exception(void);
void irq_set_enabled(uint num, bool enabled);
void irq_set_exclusive_handler(uint num, irq_handler_t handler);
void irq_remove_handler(uint num, irq_handler_t handler);
void irq_clear(uint int_num);

#endif
