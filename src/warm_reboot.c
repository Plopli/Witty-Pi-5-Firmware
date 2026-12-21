#include <hardware/gpio.h>
#include <hardware/powman.h>
#include <hardware/sync.h>
#include <hardware/timer.h>
#include <hardware/watchdog.h>
#include <hardware/structs/sio.h>
#include <hardware/structs/io_bank0.h>
#include <hardware/structs/pads_bank0.h>
#include <pico/bootrom.h>
#include <boot/picoboot_constants.h>

#include "warm_reboot.h"
#include "power.h"
#include "i2c.h"
#include "main.h"
#include "log.h"

static bool s_handoff = false;
static bool s_is_rollback = false;
static bool s_gp13_preserved = false;
static bool s_gp12_preserved = false;
static bool s_rpi_was_on = false;
static uint8_t s_saved_power_mode = POWER_MODE_NONE;

static bool s_has_action_reason = false;
static uint8_t s_saved_action_reason = 0;

static bool s_has_telemetry = false;
static uint8_t s_saved_failover_count = 0;
static uint8_t s_saved_watchdog_resets = 0;

static int8_t s_active_partition = -1;
static bool s_tbyb_pending = false;
static uint64_t s_tbyb_start_us = 0;

static void warm_reboot_restore_pin_high(uint pin) {
    /*
     * Drive the SIO latch HIGH and enable OE before handing the pad back to
     * SIO. On RP2350, PADS_BANK0_GPIOx_RESET has IE=0, so re-enable IE while
     * clearing OD before releasing ISO so gpio_get() continues to read HIGH.
     */
    sio_hw->gpio_set = (1u << pin);
    sio_hw->gpio_oe_set = (1u << pin);
    io_bank0_hw->io[pin].ctrl = GPIO_FUNC_SIO;
    hw_write_masked(&pads_bank0_hw->io[pin],
                    PADS_BANK0_GPIO0_IE_BITS,
                    PADS_BANK0_GPIO0_IE_BITS | PADS_BANK0_GPIO0_OD_BITS);
    __dsb();
    hw_clear_bits(&pads_bank0_hw->io[pin], PADS_BANK0_GPIO0_ISO_BITS);
    __dsb();
}

void warm_reboot_early_init(void) {
    s_handoff = false;
    s_is_rollback = false;
    s_gp13_preserved = false;
    s_gp12_preserved = false;
    s_rpi_was_on = false;
    s_saved_power_mode = POWER_MODE_NONE;
    s_has_action_reason = false;
    s_saved_action_reason = 0;
    s_has_telemetry = false;
    s_saved_failover_count = 0;
    s_saved_watchdog_resets = 0;
    s_active_partition = -1;
    s_tbyb_pending = false;
    s_tbyb_start_us = 0;

    uint32_t token = powman_hw->scratch[WARM_REBOOT_SCRATCH_IDX];
    if ((token & WARM_REBOOT_SCRATCH_MAGIC_MASK) != WARM_REBOOT_SCRATCH_MAGIC) {
        return;
    }

    // Consume the one-shot handoff token immediately so a later fault cannot re-enter.
    powman_hw->scratch[WARM_REBOOT_SCRATCH_IDX] = 0;

    s_handoff = true;
    s_gp13_preserved = (token & WARM_REBOOT_FLAG_GP13_HIGH) != 0u;
    s_gp12_preserved = (token & WARM_REBOOT_FLAG_GP12_HIGH) != 0u;
    s_rpi_was_on = (token & WARM_REBOOT_FLAG_RPI_WAS_ON) != 0u;
    s_is_rollback = (token & WARM_REBOOT_FLAG_ROLLBACK) != 0u;
    s_saved_power_mode = (uint8_t)((token >> WARM_REBOOT_POWER_MODE_SHIFT) &
                                   WARM_REBOOT_POWER_MODE_MASK);

    uint32_t reason_word = powman_hw->scratch[WARM_REBOOT_REASON_SCRATCH_IDX];
    powman_hw->scratch[WARM_REBOOT_REASON_SCRATCH_IDX] = 0;
    if ((reason_word & WARM_REBOOT_REASON_MAGIC_MASK) == WARM_REBOOT_REASON_MAGIC) {
        s_has_action_reason = true;
        s_saved_action_reason = (uint8_t)(reason_word & 0xFFu);
    }

    uint32_t tel = powman_hw->scratch[WARM_REBOOT_TELEMETRY_SCRATCH_IDX];
    if ((tel & WARM_REBOOT_TELEMETRY_MAGIC_MASK) == WARM_REBOOT_TELEMETRY_MAGIC) {
        s_has_telemetry = true;
        s_saved_failover_count = (uint8_t)((tel >> 8) & 0xFFu);
        s_saved_watchdog_resets = (uint8_t)(tel & 0xFFu);
        powman_hw->scratch[WARM_REBOOT_TELEMETRY_SCRATCH_IDX] = 0;
    }

    if (s_gp13_preserved) {
        warm_reboot_restore_pin_high(GPIO_PI_POWER_CTRL);
    }
    if (s_gp12_preserved) {
        warm_reboot_restore_pin_high(GPIO_DCDC_ENABLE);
    }
}

bool warm_reboot_was_handoff(void) {
    return s_handoff;
}

bool warm_reboot_was_rollback(void) {
    return s_is_rollback;
}

bool warm_reboot_gp13_preserved(void) {
    return s_gp13_preserved;
}

bool warm_reboot_gp12_preserved(void) {
    return s_gp12_preserved;
}

bool warm_reboot_rpi_was_on(void) {
    return s_rpi_was_on;
}

uint8_t warm_reboot_saved_power_mode(void) {
    return s_saved_power_mode;
}

bool warm_reboot_has_action_reason(void) {
    return s_has_action_reason;
}

uint8_t warm_reboot_saved_action_reason(void) {
    return s_saved_action_reason;
}

bool warm_reboot_has_telemetry(void) {
    return s_has_telemetry;
}

uint8_t warm_reboot_saved_failover_count(void) {
    return s_saved_failover_count;
}

uint8_t warm_reboot_saved_watchdog_resets(void) {
    return s_saved_watchdog_resets;
}

void warm_reboot_execute(uint32_t reboot_flags, uint32_t p0, uint32_t p1, bool is_rollback) {
    i2c_external_slave_pause();

    bool gp13_high = gpio_get_out_level(GPIO_PI_POWER_CTRL);
    bool gp12_high = gpio_get_out_level(GPIO_DCDC_ENABLE);
    bool rpi_on = (current_rpi_state == STATE_ON);
    uint8_t mode = get_power_mode();
    uint8_t reason = get_action_reason();

    powman_hw->scratch[WARM_REBOOT_TELEMETRY_SCRATCH_IDX] =
        WARM_REBOOT_TELEMETRY_MAGIC |
        ((uint32_t)power_get_failover_count() << 8) |
        (uint32_t)power_get_watchdog_reset_count();

    powman_hw->scratch[WARM_REBOOT_SCRATCH_IDX] =
        WARM_REBOOT_SCRATCH_MAGIC |
        (gp13_high ? WARM_REBOOT_FLAG_GP13_HIGH : 0u) |
        (gp12_high ? WARM_REBOOT_FLAG_GP12_HIGH : 0u) |
        (rpi_on ? WARM_REBOOT_FLAG_RPI_WAS_ON : 0u) |
        (is_rollback ? WARM_REBOOT_FLAG_ROLLBACK : 0u) |
        (((uint32_t)mode & WARM_REBOOT_POWER_MODE_MASK) << WARM_REBOOT_POWER_MODE_SHIFT);

    powman_hw->scratch[WARM_REBOOT_REASON_SCRATCH_IDX] =
        WARM_REBOOT_REASON_MAGIC | (uint32_t)reason;

    if (gp13_high) {
        hw_set_bits(&pads_bank0_hw->io[GPIO_PI_POWER_CTRL], PADS_BANK0_GPIO0_ISO_BITS);
    }
    if (gp12_high) {
        hw_set_bits(&pads_bank0_hw->io[GPIO_DCDC_ENABLE], PADS_BANK0_GPIO0_ISO_BITS);
    }
    __dsb();

    watchdog_disable();
    rom_reboot(reboot_flags | REBOOT2_FLAG_NO_RETURN_ON_SUCCESS, 10, p0, p1);
}

void warm_reboot_tbyb_init(void) {
    boot_info_t info = {0};
    if (rom_get_boot_info(&info)) {
        s_active_partition = info.partition;
        s_tbyb_pending = (info.tbyb_and_update_info & BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING) != 0u;
        if (s_tbyb_pending) {
            s_tbyb_start_us = time_us_64();
        }
    } else {
        s_active_partition = -1;
        s_tbyb_pending = false;
    }
}

void warm_reboot_tbyb_process_task(void) {
    if (!s_tbyb_pending) {
        return;
    }
    if ((time_us_64() - s_tbyb_start_us) >= WARM_REBOOT_TBYB_TIMEOUT_US) {
        s_tbyb_pending = false;
        debug_log("TBYB commit timeout; rolling back cleanly\n");
        warm_reboot_execute(REBOOT2_FLAG_REBOOT_TYPE_NORMAL, 0, 0, true);
    }
}

bool warm_reboot_tbyb_is_pending(void) {
    return s_tbyb_pending;
}

int8_t warm_reboot_get_active_partition(void) {
    return s_active_partition;
}

void warm_reboot_tbyb_mark_committed(void) {
    s_tbyb_pending = false;
}
