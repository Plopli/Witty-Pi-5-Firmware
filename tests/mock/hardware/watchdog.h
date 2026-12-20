#ifndef MOCK_DST_HARDWARE_WATCHDOG_H
#define MOCK_DST_HARDWARE_WATCHDOG_H

#include <stdbool.h>
#include <stdint.h>

static inline void watchdog_enable(uint32_t delay_ms, bool pause_on_debug) {
    (void)delay_ms;
    (void)pause_on_debug;
}
static inline void watchdog_update(void) {}
static inline void watchdog_disable(void) {}
static inline bool watchdog_caused_reboot(void) { return false; }

#endif
