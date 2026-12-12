#ifndef MOCK_HARDWARE_STRUCTS_ADC_H
#define MOCK_HARDWARE_STRUCTS_ADC_H

#include <stdint.h>

typedef struct {
    volatile uint32_t cs;
} adc_hw_t;

extern adc_hw_t *const adc_hw;

#endif
