#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "hardware/gpio.h"
#include "hardware/powman.h"
#include "hardware/structs/sio.h"
#include "hardware/structs/io_bank0.h"
#include "hardware/structs/pads_bank0.h"
#include "pico/bootrom.h"
#include "boot/picoboot_constants.h"

#include "warm_reboot.h"
#include "power.h"
#include "i2c.h"
#include "main.h"
#include "log.h"

DEFINE_FFF_GLOBALS;

static sio_hw_t fake_sio_hw;
static io_bank0_hw_t fake_io_bank0_hw;
static pads_bank0_hw_t fake_pads_bank0_hw;

sio_hw_t *const sio_hw = &fake_sio_hw;
io_bank0_hw_t *const io_bank0_hw = &fake_io_bank0_hw;
pads_bank0_hw_t *const pads_bank0_hw = &fake_pads_bank0_hw;

uint8_t current_rpi_state = STATE_OFF;

FAKE_VALUE_FUNC(bool, i2c_external_slave_pause);
FAKE_VALUE_FUNC(uint8_t, get_power_mode);
FAKE_VALUE_FUNC(uint8_t, get_action_reason);
FAKE_VALUE_FUNC(uint8_t, power_get_failover_count);
FAKE_VALUE_FUNC(uint8_t, power_get_watchdog_reset_count);
FAKE_VOID_FUNC(watchdog_disable);
FAKE_VALUE_FUNC(int, rom_reboot, uint32_t, uint32_t, uint32_t, uint32_t);
FAKE_VALUE_FUNC(int, rom_get_boot_info, boot_info_t *);

static uint32_t iso_clear_count = 0;
static bool iso_clear_order_ok = true;
static uint32_t iso_cleared_pins = 0;

void debug_log(const char *fmt, ...) {
    (void)fmt;
}

void mock_on_hw_clear_bits(volatile uint32_t *addr, uint32_t mask) {
    if ((mask & PADS_BANK0_GPIO0_ISO_BITS) == 0u) {
        return;
    }
    for (uint pin = 0; pin < 48u; ++pin) {
        if (addr == &pads_bank0_hw->io[pin]) {
            iso_clear_count++;
            iso_cleared_pins |= (1u << pin);
            /* Verify exact glitch-free handoff invariants BEFORE ISO is released. */
            if ((sio_hw->gpio_set & (1u << pin)) == 0u ||
                (sio_hw->gpio_oe_set & (1u << pin)) == 0u ||
                io_bank0_hw->io[pin].ctrl != GPIO_FUNC_SIO ||
                (*addr & PADS_BANK0_GPIO0_ISO_BITS) == 0u ||
                (*addr & PADS_BANK0_GPIO0_IE_BITS) == 0u ||
                (*addr & PADS_BANK0_GPIO0_OD_BITS) != 0u) {
                iso_clear_order_ok = false;
            }
        }
    }
}

void setUp(void) {
    mock_pico_reset();
    memset(&fake_sio_hw, 0, sizeof(fake_sio_hw));
    memset(&fake_io_bank0_hw, 0, sizeof(fake_io_bank0_hw));
    memset(&fake_pads_bank0_hw, 0, sizeof(fake_pads_bank0_hw));
    current_rpi_state = STATE_OFF;

    iso_clear_count = 0;
    iso_clear_order_ok = true;
    iso_cleared_pins = 0;

    RESET_FAKE(i2c_external_slave_pause);
    RESET_FAKE(get_power_mode);
    RESET_FAKE(get_action_reason);
    RESET_FAKE(power_get_failover_count);
    RESET_FAKE(power_get_watchdog_reset_count);
    RESET_FAKE(watchdog_disable);
    RESET_FAKE(rom_reboot);
    RESET_FAKE(rom_get_boot_info);
    FFF_RESET_HISTORY();
}

void tearDown(void) {
}

static void test_cold_boot_leaves_handoff_false_and_gpios_untouched(void) {
    pads_bank0_hw->io[GPIO_PI_POWER_CTRL] = PADS_BANK0_GPIO0_ISO_BITS;
    pads_bank0_hw->io[GPIO_DCDC_ENABLE] = PADS_BANK0_GPIO0_ISO_BITS;
    io_bank0_hw->io[GPIO_PI_POWER_CTRL].ctrl = 0x1Fu;
    io_bank0_hw->io[GPIO_DCDC_ENABLE].ctrl = 0x1Fu;

    warm_reboot_early_init();

    TEST_ASSERT_FALSE(warm_reboot_was_handoff());
    TEST_ASSERT_FALSE(warm_reboot_was_rollback());
    TEST_ASSERT_FALSE(warm_reboot_gp13_preserved());
    TEST_ASSERT_FALSE(warm_reboot_gp12_preserved());
    TEST_ASSERT_FALSE(warm_reboot_rpi_was_on());
    TEST_ASSERT_EQUAL_UINT8(POWER_MODE_NONE, warm_reboot_saved_power_mode());
    TEST_ASSERT_FALSE(warm_reboot_has_action_reason());
    TEST_ASSERT_FALSE(warm_reboot_has_telemetry());

    TEST_ASSERT_EQUAL_HEX32(0u, sio_hw->gpio_set);
    TEST_ASSERT_EQUAL_HEX32(0u, sio_hw->gpio_oe_set);
    TEST_ASSERT_EQUAL_HEX32(0x1Fu, io_bank0_hw->io[GPIO_PI_POWER_CTRL].ctrl);
    TEST_ASSERT_EQUAL_HEX32(0x1Fu, io_bank0_hw->io[GPIO_DCDC_ENABLE].ctrl);
    TEST_ASSERT_EQUAL_HEX32(PADS_BANK0_GPIO0_ISO_BITS, pads_bank0_hw->io[GPIO_PI_POWER_CTRL]);
    TEST_ASSERT_EQUAL_HEX32(PADS_BANK0_GPIO0_ISO_BITS, pads_bank0_hw->io[GPIO_DCDC_ENABLE]);
    TEST_ASSERT_EQUAL_UINT32(0u, iso_clear_count);
}

static void test_warm_handoff_decodes_clears_scratch_and_restores_in_order(void) {
    /* Simulate RP2350 reset state for isolated pads (ISO=1, OD=1 to ensure cleared, IE=0). */
    pads_bank0_hw->io[GPIO_PI_POWER_CTRL] = PADS_BANK0_GPIO0_ISO_BITS | PADS_BANK0_GPIO0_OD_BITS;
    pads_bank0_hw->io[GPIO_DCDC_ENABLE] = PADS_BANK0_GPIO0_ISO_BITS | PADS_BANK0_GPIO0_OD_BITS;

    powman_hw->scratch[WARM_REBOOT_TELEMETRY_SCRATCH_IDX] =
        WARM_REBOOT_TELEMETRY_MAGIC | (5u << 8) | 2u;
    powman_hw->scratch[WARM_REBOOT_SCRATCH_IDX] =
        WARM_REBOOT_SCRATCH_MAGIC |
        WARM_REBOOT_FLAG_GP13_HIGH |
        WARM_REBOOT_FLAG_GP12_HIGH |
        WARM_REBOOT_FLAG_RPI_WAS_ON |
        WARM_REBOOT_FLAG_ROLLBACK |
        ((uint32_t)POWER_MODE_VIN << WARM_REBOOT_POWER_MODE_SHIFT);
    powman_hw->scratch[WARM_REBOOT_REASON_SCRATCH_IDX] =
        WARM_REBOOT_REASON_MAGIC | 0x83u;

    warm_reboot_early_init();

    TEST_ASSERT_TRUE(warm_reboot_was_handoff());
    TEST_ASSERT_TRUE(warm_reboot_was_rollback());
    TEST_ASSERT_TRUE(warm_reboot_gp13_preserved());
    TEST_ASSERT_TRUE(warm_reboot_gp12_preserved());
    TEST_ASSERT_TRUE(warm_reboot_rpi_was_on());
    TEST_ASSERT_EQUAL_UINT8(POWER_MODE_VIN, warm_reboot_saved_power_mode());
    TEST_ASSERT_TRUE(warm_reboot_has_action_reason());
    TEST_ASSERT_EQUAL_HEX8(0x83u, warm_reboot_saved_action_reason());
    TEST_ASSERT_TRUE(warm_reboot_has_telemetry());
    TEST_ASSERT_EQUAL_UINT8(5u, warm_reboot_saved_failover_count());
    TEST_ASSERT_EQUAL_UINT8(2u, warm_reboot_saved_watchdog_resets());

    /* One-shot scratch registers must be cleared immediately. */
    TEST_ASSERT_EQUAL_HEX32(0u, powman_hw->scratch[WARM_REBOOT_TELEMETRY_SCRATCH_IDX]);
    TEST_ASSERT_EQUAL_HEX32(0u, powman_hw->scratch[WARM_REBOOT_SCRATCH_IDX]);
    TEST_ASSERT_EQUAL_HEX32(0u, powman_hw->scratch[WARM_REBOOT_REASON_SCRATCH_IDX]);

    /* Verify exact SIO -> IO_BANK0 -> IE=1/OD=0 (while ISO=1) -> clear ISO sequence. */
    TEST_ASSERT_EQUAL_UINT32(2u, iso_clear_count);
    TEST_ASSERT_TRUE(iso_clear_order_ok);
    TEST_ASSERT_EQUAL_HEX32((1u << GPIO_PI_POWER_CTRL) | (1u << GPIO_DCDC_ENABLE), iso_cleared_pins);
    TEST_ASSERT_EQUAL_HEX32(PADS_BANK0_GPIO0_IE_BITS, pads_bank0_hw->io[GPIO_PI_POWER_CTRL]);
    TEST_ASSERT_EQUAL_HEX32(PADS_BANK0_GPIO0_IE_BITS, pads_bank0_hw->io[GPIO_DCDC_ENABLE]);
}

static void test_warm_reboot_execute_saves_state_isolates_and_reboots(void) {
    current_rpi_state = STATE_ON;
    get_power_mode_fake.return_val = POWER_MODE_VIN;
    get_action_reason_fake.return_val = 0x19u;
    power_get_failover_count_fake.return_val = 3u;
    power_get_watchdog_reset_count_fake.return_val = 1u;
    mock_pico_set_gpio_state(GPIO_PI_POWER_CTRL, true);
    mock_pico_set_gpio_state(GPIO_DCDC_ENABLE, false);

    warm_reboot_execute(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE, 0x100F9000u, 0u, false);

    TEST_ASSERT_EQUAL_UINT(1u, i2c_external_slave_pause_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1u, watchdog_disable_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1u, rom_reboot_fake.call_count);
    TEST_ASSERT_EQUAL_HEX32(
        REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE | REBOOT2_FLAG_NO_RETURN_ON_SUCCESS,
        rom_reboot_fake.arg0_val
    );
    TEST_ASSERT_EQUAL_UINT32(10u, rom_reboot_fake.arg1_val);
    TEST_ASSERT_EQUAL_HEX32(0x100F9000u, rom_reboot_fake.arg2_val);
    TEST_ASSERT_EQUAL_UINT32(0u, rom_reboot_fake.arg3_val);

    TEST_ASSERT_EQUAL_HEX32(
        WARM_REBOOT_TELEMETRY_MAGIC | (3u << 8) | 1u,
        powman_hw->scratch[WARM_REBOOT_TELEMETRY_SCRATCH_IDX]
    );
    TEST_ASSERT_EQUAL_HEX32(
        WARM_REBOOT_SCRATCH_MAGIC |
        WARM_REBOOT_FLAG_GP13_HIGH |
        WARM_REBOOT_FLAG_RPI_WAS_ON |
        ((uint32_t)POWER_MODE_VIN << WARM_REBOOT_POWER_MODE_SHIFT),
        powman_hw->scratch[WARM_REBOOT_SCRATCH_IDX]
    );
    TEST_ASSERT_EQUAL_HEX32(
        WARM_REBOOT_REASON_MAGIC | 0x19u,
        powman_hw->scratch[WARM_REBOOT_REASON_SCRATCH_IDX]
    );
    TEST_ASSERT_EQUAL_HEX32(
        PADS_BANK0_GPIO0_ISO_BITS,
        pads_bank0_hw->io[GPIO_PI_POWER_CTRL] & PADS_BANK0_GPIO0_ISO_BITS
    );
    TEST_ASSERT_EQUAL_HEX32(
        0u,
        pads_bank0_hw->io[GPIO_DCDC_ENABLE] & PADS_BANK0_GPIO0_ISO_BITS
    );
}

static boot_info_t fake_boot_info;
static int fake_rom_get_boot_info(boot_info_t *info) {
    *info = fake_boot_info;
    return 1;
}

static void test_tbyb_rollback_triggers_at_15s_when_uncommitted(void) {
    memset(&fake_boot_info, 0, sizeof(fake_boot_info));
    fake_boot_info.partition = 1;
    fake_boot_info.tbyb_and_update_info = BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING;
    rom_get_boot_info_fake.custom_fake = fake_rom_get_boot_info;

    current_rpi_state = STATE_ON;
    get_power_mode_fake.return_val = POWER_MODE_VUSB;
    mock_pico_set_gpio_state(GPIO_PI_POWER_CTRL, true);
    mock_pico_set_time_us(1000000ULL);

    warm_reboot_tbyb_init();
    TEST_ASSERT_TRUE(warm_reboot_tbyb_is_pending());
    TEST_ASSERT_EQUAL_INT8(1, warm_reboot_get_active_partition());

    mock_pico_advance_time_us(WARM_REBOOT_TBYB_TIMEOUT_US - 1ULL);
    warm_reboot_tbyb_process_task();
    TEST_ASSERT_EQUAL_UINT(0u, rom_reboot_fake.call_count);
    TEST_ASSERT_TRUE(warm_reboot_tbyb_is_pending());

    mock_pico_advance_time_us(1ULL);
    warm_reboot_tbyb_process_task();
    TEST_ASSERT_FALSE(warm_reboot_tbyb_is_pending());
    TEST_ASSERT_EQUAL_UINT(1u, rom_reboot_fake.call_count);
    TEST_ASSERT_EQUAL_HEX32(
        REBOOT2_FLAG_REBOOT_TYPE_NORMAL | REBOOT2_FLAG_NO_RETURN_ON_SUCCESS,
        rom_reboot_fake.arg0_val
    );
    TEST_ASSERT_TRUE((powman_hw->scratch[WARM_REBOOT_SCRATCH_IDX] & WARM_REBOOT_FLAG_ROLLBACK) != 0u);
    TEST_ASSERT_EQUAL_HEX32(
        PADS_BANK0_GPIO0_ISO_BITS,
        pads_bank0_hw->io[GPIO_PI_POWER_CTRL] & PADS_BANK0_GPIO0_ISO_BITS
    );
}

static void test_tbyb_mark_committed_prevents_rollback(void) {
    memset(&fake_boot_info, 0, sizeof(fake_boot_info));
    fake_boot_info.partition = 0;
    fake_boot_info.tbyb_and_update_info = BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING;
    rom_get_boot_info_fake.custom_fake = fake_rom_get_boot_info;

    mock_pico_set_time_us(5000000ULL);
    warm_reboot_tbyb_init();
    TEST_ASSERT_TRUE(warm_reboot_tbyb_is_pending());

    mock_pico_advance_time_us(5000000ULL);
    warm_reboot_tbyb_mark_committed();
    TEST_ASSERT_FALSE(warm_reboot_tbyb_is_pending());

    mock_pico_advance_time_us(WARM_REBOOT_TBYB_TIMEOUT_US * 2ULL);
    warm_reboot_tbyb_process_task();
    TEST_ASSERT_EQUAL_UINT(0u, rom_reboot_fake.call_count);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_cold_boot_leaves_handoff_false_and_gpios_untouched);
    RUN_TEST(test_warm_handoff_decodes_clears_scratch_and_restores_in_order);
    RUN_TEST(test_warm_reboot_execute_saves_state_isolates_and_reboots);
    RUN_TEST(test_tbyb_rollback_triggers_at_15s_when_uncommitted);
    RUN_TEST(test_tbyb_mark_committed_prevents_rollback);
    return UNITY_END();
}
