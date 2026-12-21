#ifndef _WARM_REBOOT_H_
#define _WARM_REBOOT_H_

#include <stdbool.h>
#include <stdint.h>

// POWMAN scratch[1]: telemetry counters persisted across hibernate / warm reboot
#define WARM_REBOOT_TELEMETRY_SCRATCH_IDX   1u
#define WARM_REBOOT_TELEMETRY_MAGIC         0x5A0000u
#define WARM_REBOOT_TELEMETRY_MAGIC_MASK    0xFF0000u

// POWMAN scratch[2]: warm-handoff token ('PW' << 16)
#define WARM_REBOOT_SCRATCH_IDX             2u
#define WARM_REBOOT_SCRATCH_MAGIC           0x50570000u
#define WARM_REBOOT_SCRATCH_MAGIC_MASK      0xFFFF0000u
#define WARM_REBOOT_FLAG_GP13_HIGH          (1u << 0)
#define WARM_REBOOT_FLAG_GP12_HIGH          (1u << 1)
#define WARM_REBOOT_FLAG_RPI_WAS_ON         (1u << 2)
#define WARM_REBOOT_FLAG_ROLLBACK           (1u << 3)
#define WARM_REBOOT_POWER_MODE_SHIFT        8u
#define WARM_REBOOT_POWER_MODE_MASK         0xFFu

// POWMAN scratch[3]: preserved action_reason register ('RE' << 16)
#define WARM_REBOOT_REASON_SCRATCH_IDX      3u
#define WARM_REBOOT_REASON_MAGIC            0x52450000u
#define WARM_REBOOT_REASON_MAGIC_MASK       0xFFFF0000u

// TBYB commit deadline (15 s monotonic window before glitch-free rollback)
#define WARM_REBOOT_TBYB_TIMEOUT_US         15000000ULL

/**
 * Decode POWMAN warm-reboot handoff scratch registers and restore GP13/GP12
 * outputs without dropping PADS_BANK0.ISO prematurely.
 * Must be called at the very start of main().
 */
void warm_reboot_early_init(void);

bool warm_reboot_was_handoff(void);
bool warm_reboot_was_rollback(void);
bool warm_reboot_gp13_preserved(void);
bool warm_reboot_gp12_preserved(void);
bool warm_reboot_rpi_was_on(void);
uint8_t warm_reboot_saved_power_mode(void);

bool warm_reboot_has_action_reason(void);
uint8_t warm_reboot_saved_action_reason(void);

bool warm_reboot_has_telemetry(void);
uint8_t warm_reboot_saved_failover_count(void);
uint8_t warm_reboot_saved_watchdog_resets(void);

/**
 * Execute a glitch-free RP2350 BootROM reboot while isolating active GP13/GP12
 * power-control pads via PADS_BANK0.ISO.
 */
void warm_reboot_execute(uint32_t reboot_flags, uint32_t p0, uint32_t p1, bool is_rollback);

/** Query BootROM boot info to detect active partition and TBYB pending state. */
void warm_reboot_tbyb_init(void);

/** Main-loop watchdog guard: roll back cleanly if TBYB is uncommitted at 15 s. */
void warm_reboot_tbyb_process_task(void);

bool warm_reboot_tbyb_is_pending(void);
int8_t warm_reboot_get_active_partition(void);
void warm_reboot_tbyb_mark_committed(void);

#endif
