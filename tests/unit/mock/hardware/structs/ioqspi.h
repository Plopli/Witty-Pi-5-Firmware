#ifndef MOCK_HARDWARE_STRUCTS_IOQSPI_H
#define MOCK_HARDWARE_STRUCTS_IOQSPI_H

#include <stdint.h>

#define IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB  12u
#define IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS (0x3u << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB)

#ifndef GPIO_OVERRIDE_NORMAL
#define GPIO_OVERRIDE_NORMAL 0u
#endif
#ifndef GPIO_OVERRIDE_LOW
#define GPIO_OVERRIDE_LOW 2u
#endif

typedef struct {
    volatile uint32_t status;
    volatile uint32_t ctrl;
} ioqspi_ctrl_hw_t;

typedef struct {
    ioqspi_ctrl_hw_t io[6];
} ioqspi_hw_t;

extern ioqspi_hw_t *const ioqspi_hw;

#endif
