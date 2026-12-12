#ifndef MOCK_HARDWARE_ADC_H
#define MOCK_HARDWARE_ADC_H

#include <stdbool.h>
#include <stdint.h>
#include "pico/types.h"

void adc_init(void);
void adc_gpio_init(uint gpio);
void adc_select_input(uint input);

#endif
