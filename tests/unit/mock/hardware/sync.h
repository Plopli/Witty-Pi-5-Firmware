#ifndef MOCK_HARDWARE_SYNC_H
#define MOCK_HARDWARE_SYNC_H

#include <stdint.h>

uint32_t save_and_disable_interrupts(void);
void restore_interrupts(uint32_t status);
void __dmb(void);
void __dsb(void);
void __wfi(void);
void tight_loop_contents(void);

#endif
