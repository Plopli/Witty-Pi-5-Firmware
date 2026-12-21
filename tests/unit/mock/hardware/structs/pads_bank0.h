#ifndef MOCK_HARDWARE_STRUCTS_PADS_BANK0_H
#define MOCK_HARDWARE_STRUCTS_PADS_BANK0_H

#include <stdint.h>

#define PADS_BANK0_GPIO0_ISO_BITS  0x00000100u
#define PADS_BANK0_GPIO0_OD_BITS   0x00000080u
#define PADS_BANK0_GPIO0_IE_BITS   0x00000040u

typedef struct {
    volatile uint32_t voltage_select;
    volatile uint32_t io[48];
} pads_bank0_hw_t;

extern pads_bank0_hw_t *const pads_bank0_hw;

void mock_on_hw_clear_bits(volatile uint32_t *addr, uint32_t mask);

static inline void hw_set_bits(volatile uint32_t *addr, uint32_t mask) {
    *addr |= mask;
}

static inline void hw_clear_bits(volatile uint32_t *addr, uint32_t mask) {
    mock_on_hw_clear_bits(addr, mask);
    *addr &= ~mask;
}

#endif
