#ifndef MOCK_HARDWARE_STRUCTS_SIO_H
#define MOCK_HARDWARE_STRUCTS_SIO_H

#include <stdint.h>

#define SIO_GPIO_HI_IN_QSPI_CSN_BITS (1u << 1)

typedef struct {
    volatile uint32_t gpio_hi_in;
} sio_hw_t;

extern sio_hw_t *const sio_hw;

#endif
