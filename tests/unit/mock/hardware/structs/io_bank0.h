#ifndef MOCK_HARDWARE_STRUCTS_IO_BANK0_H
#define MOCK_HARDWARE_STRUCTS_IO_BANK0_H

#include <stdint.h>

typedef struct {
    volatile uint32_t status;
    volatile uint32_t ctrl;
} io_bank0_status_ctrl_hw_t;

typedef struct {
    io_bank0_status_ctrl_hw_t io[48];
} io_bank0_hw_t;

extern io_bank0_hw_t *const io_bank0_hw;

#endif
