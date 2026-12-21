#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"
#include "pico/error.h"
#include "pico/stdio.h"
#include "hardware/powman.h"
#include "hardware/watchdog.h"
#include "tusb.h"

#include "power.h"
#include "hibernate.h"
#include "warm_reboot.h"
#include "main.h"
#include "conf.h"
#include "adc.h"
#include "rtc.h"
#include "ts.h"
#include "i2c.h"
#include "led.h"
#include "dummy_load.h"
#include "script.h"
#include "fatfs_disk.h"
#include "usb_msc_device.h"
#include "dst.h"
#include "button.h"
#include "log.h"

DEFINE_FFF_GLOBALS;

extern int64_t rpi_off_intermittent_task_callback(alarm_id_t id, void *user_data);
extern void schedule_rpi_off_intermittent_task(void);
extern int power_low_counter;

/* --- Fakes for external modules linked with src/power.c and src/hibernate.c --- */

FAKE_VALUE_FUNC(uint16_t, get_vusb_mv);
FAKE_VALUE_FUNC(uint16_t, get_vin_mv);

FAKE_VOID_FUNC(request_rpi_shutdown, bool);

FAKE_VALUE_FUNC(bool, conf_set, const char *, uint8_t);
FAKE_VOID_FUNC(conf_sync);
FAKE_VOID_FUNC(process_conf_task);

FAKE_VALUE_FUNC(bool, apply_dst_if_needed);
FAKE_VALUE_FUNC(bool, load_and_schedule_alarm, bool);
FAKE_VALUE_FUNC(uint8_t, rtc_get_alarm_type);
FAKE_VALUE_FUNC(bool, rtc_has_pending_alarm_conf);
FAKE_VALUE_FUNC(bool, rtc_flush_pending_alarm_conf);
FAKE_VALUE_FUNC(bool, rtc_has_pending_powman_sync);
FAKE_VOID_FUNC(rtc_flush_pending_powman_sync);
FAKE_VOID_FUNC(rtc_restore_alarm_type_after_hibernate, uint8_t);
FAKE_VALUE_FUNC(bool, can_cur_time_turn_off_rpi);

FAKE_VALUE_FUNC(bool, can_temperature_turn_off_rpi);

FAKE_VOID_FUNC(control_led, bool, int);
FAKE_VOID_FUNC(dummy_load_control, bool, int);
FAKE_VALUE_FUNC(bool, load_script, bool);

FAKE_VALUE_FUNC(bool, is_fatfs_mounted);
FAKE_VALUE_FUNC(bool, is_usb_msc_device_mounted);
FAKE_VOID_FUNC(usb_msc_mark_ejected_and_wait, uint32_t);
FAKE_VALUE_FUNC(bool, dst_get_next_wakeup_ms, uint64_t *);

FAKE_VOID_FUNC(process_log_task);
FAKE_VALUE_FUNC(bool, is_log_saving_to_file);
FAKE_VOID_FUNC(save_logs_to_file);
FAKE_VALUE_FUNC(bool, button_has_pending_event);
FAKE_VALUE_FUNC(bool, ts_has_pending_alert);
FAKE_VOID_FUNC(stdio_init_all);
FAKE_VALUE_FUNC(bool, tud_connect);
FAKE_VOID_FUNC(watchdog_enable, uint32_t, bool);
FAKE_VOID_FUNC(watchdog_update);
FAKE_VOID_FUNC(watchdog_disable);

FAKE_VALUE_FUNC(bool, warm_reboot_was_handoff);
FAKE_VALUE_FUNC(bool, warm_reboot_gp13_preserved);
FAKE_VALUE_FUNC(bool, warm_reboot_gp12_preserved);
FAKE_VALUE_FUNC(bool, warm_reboot_rpi_was_on);
FAKE_VALUE_FUNC(uint8_t, warm_reboot_saved_power_mode);
FAKE_VALUE_FUNC(bool, warm_reboot_has_action_reason);
FAKE_VALUE_FUNC(uint8_t, warm_reboot_saved_action_reason);
FAKE_VALUE_FUNC(bool, ota_is_active);

/* Configurable conf_get stub */
static uint8_t fake_ps_priority;
static uint8_t fake_power_cut_delay;
static uint8_t fake_low_voltage;
static uint8_t fake_recovery_voltage;
static uint8_t fake_voltage_confirm_count;
static uint8_t fake_pulse_interval;
static uint8_t fake_vin_hot_standby;
static uint8_t fake_watchdog;
static uint8_t fake_low_voltage_debounce;
static uint8_t fake_early_power_cut;

uint8_t conf_get(const char *key) {
    if (strcmp(key, CONF_PS_PRIORITY) == 0) return fake_ps_priority;
    if (strcmp(key, CONF_POWER_CUT_DELAY) == 0) return fake_power_cut_delay;
    if (strcmp(key, CONF_LOW_VOLTAGE) == 0) return fake_low_voltage;
    if (strcmp(key, CONF_RECOVERY_VOLTAGE) == 0) return fake_recovery_voltage;
    if (strcmp(key, CONF_VOLTAGE_CONFIRM_COUNT) == 0) return fake_voltage_confirm_count;
    if (strcmp(key, CONF_PULSE_INTERVAL) == 0) return fake_pulse_interval;
    if (strcmp(key, CONF_VIN_HOT_STANDBY) == 0) return fake_vin_hot_standby;
    if (strcmp(key, CONF_WATCHDOG) == 0) return fake_watchdog;
    if (strcmp(key, CONF_LOW_VOLTAGE_DEBOUNCE) == 0) return fake_low_voltage_debounce;
    if (strcmp(key, CONF_EARLY_POWER_CUT) == 0) return fake_early_power_cut;
    return 0;
}

void debug_log(const char *fmt, ...) {
    (void)fmt;
}

static void set_active_low_wake_lines_idle(void) {
    mock_pico_set_gpio_state(GPIO_BUTTON, true);
    mock_pico_set_gpio_state(GPIO_RTC_INT, true);
    mock_pico_set_gpio_state(GPIO_TS_INT, true);
}

void setUp(void) {
    mock_pico_reset();

    RESET_FAKE(get_vusb_mv);
    RESET_FAKE(get_vin_mv);
    RESET_FAKE(request_rpi_shutdown);
    RESET_FAKE(conf_set);
    RESET_FAKE(conf_sync);
    RESET_FAKE(process_conf_task);
    RESET_FAKE(apply_dst_if_needed);
    RESET_FAKE(load_and_schedule_alarm);
    RESET_FAKE(rtc_get_alarm_type);
    RESET_FAKE(rtc_has_pending_alarm_conf);
    RESET_FAKE(rtc_flush_pending_alarm_conf);
    RESET_FAKE(rtc_has_pending_powman_sync);
    RESET_FAKE(rtc_flush_pending_powman_sync);
    RESET_FAKE(rtc_restore_alarm_type_after_hibernate);
    RESET_FAKE(can_cur_time_turn_off_rpi);
    RESET_FAKE(can_temperature_turn_off_rpi);
    RESET_FAKE(control_led);
    RESET_FAKE(dummy_load_control);
    RESET_FAKE(load_script);
    RESET_FAKE(is_fatfs_mounted);
    RESET_FAKE(is_usb_msc_device_mounted);
    RESET_FAKE(usb_msc_mark_ejected_and_wait);
    RESET_FAKE(dst_get_next_wakeup_ms);
    RESET_FAKE(process_log_task);
    RESET_FAKE(is_log_saving_to_file);
    RESET_FAKE(save_logs_to_file);
    RESET_FAKE(button_has_pending_event);
    RESET_FAKE(ts_has_pending_alert);
    RESET_FAKE(stdio_init_all);
    RESET_FAKE(tud_connect);
    RESET_FAKE(watchdog_enable);
    RESET_FAKE(watchdog_update);
    RESET_FAKE(watchdog_disable);
    RESET_FAKE(warm_reboot_was_handoff);
    RESET_FAKE(warm_reboot_gp13_preserved);
    RESET_FAKE(warm_reboot_gp12_preserved);
    RESET_FAKE(warm_reboot_rpi_was_on);
    RESET_FAKE(warm_reboot_saved_power_mode);
    RESET_FAKE(warm_reboot_has_action_reason);
    RESET_FAKE(warm_reboot_saved_action_reason);
    RESET_FAKE(ota_is_active);
    FFF_RESET_HISTORY();

    fake_ps_priority = POWER_SOURCE_PRIORITY_VUSB;
    fake_power_cut_delay = 2;
    fake_low_voltage = 0;
    fake_recovery_voltage = 0;
    fake_voltage_confirm_count = 0;
    fake_pulse_interval = 10;
    fake_vin_hot_standby = 0;
    fake_watchdog = 0;
    fake_low_voltage_debounce = 0;
    fake_early_power_cut = 0;
    power_restore_telemetry_after_hibernate(0, 0);
    power_set_hw_watchdog_reboot(false);

    get_vusb_mv_fake.return_val = 5000;
    get_vin_mv_fake.return_val = 12000;
    conf_set_fake.return_val = true;
    rtc_get_alarm_type_fake.return_val = ALARM_TYPE_NONE;
    rtc_has_pending_alarm_conf_fake.return_val = false;
    rtc_flush_pending_alarm_conf_fake.return_val = true;
    rtc_has_pending_powman_sync_fake.return_val = false;
    can_cur_time_turn_off_rpi_fake.return_val = false;
    can_temperature_turn_off_rpi_fake.return_val = false;
    load_script_fake.return_val = false;
    is_fatfs_mounted_fake.return_val = true;
    is_usb_msc_device_mounted_fake.return_val = false;
    dst_get_next_wakeup_ms_fake.return_val = false;
    button_has_pending_event_fake.return_val = false;
    ts_has_pending_alert_fake.return_val = false;

    hibernate_init();
    hibernate_clear_forced_entry();
    hibernate_skip_usb_grace();
    set_active_low_wake_lines_idle();

    power_clear_vin_recoverable();
    power_init();
}

void tearDown(void) {
}

static void boot_pi_to_on_state(void) {
    TEST_ASSERT_TRUE(request_startup(ACTION_REASON_BUTTON_CLICK));
    TEST_ASSERT_EQUAL_UINT8(STATE_STARTING, current_rpi_state);
    clear_system_up_timer();
    TEST_ASSERT_EQUAL_UINT8(STATE_ON, current_rpi_state);
    TEST_ASSERT_TRUE(is_rpi_powered());
}

static void test_dcdc_enable_in_isr_does_not_sleep(void) {
    boot_pi_to_on_state();

    /* Switch priority to VIN while GPIO_DCDC_ENABLE (GP12) is currently low. */
    fake_ps_priority = POWER_SOURCE_PRIORITY_VIN;
    mock_pico_set_gpio_state(12, false);

    mock_pico_set_in_isr(true);
    int poll_rc = power_source_polling();
    mock_pico_set_in_isr(false);

    TEST_ASSERT_EQUAL_INT(POWERED_BY_VIN_NO_ACTION, poll_rc);
    TEST_ASSERT_TRUE(mock_pico_get_gpio_state(12));
    TEST_ASSERT_EQUAL_UINT32(0, mock_pico_get_sleep_in_isr_count());
    TEST_ASSERT_EQUAL_UINT64(10000, mock_pico_get_busy_wait_us_total());
}

static void test_reboot_power_cycle_uses_timer_not_isr_sleep_and_blocks_hibernate(void) {
    boot_pi_to_on_state();

    TEST_ASSERT_TRUE(request_shutdown(true, ACTION_REASON_EXTERNAL_REBOOT));
    TEST_ASSERT_EQUAL_UINT8(STATE_STOPPING, current_rpi_state);
    TEST_ASSERT_FALSE(power_is_restart_pending());

    /* Advance past CONF_POWER_CUT_DELAY (2s) so power_off_callback fires in ISR. */
    mock_pico_advance_time_us(2000000);

    /* Power cut is deferred out of the timer ISR to power_process_task(). */
    TEST_ASSERT_EQUAL_UINT32(0, mock_pico_get_sleep_in_isr_count());
    TEST_ASSERT_EQUAL_UINT8(STATE_STOPPING, current_rpi_state);
    TEST_ASSERT_TRUE(is_rpi_powered());

    power_process_task();

    TEST_ASSERT_EQUAL_UINT8(STATE_OFF, current_rpi_state);
    TEST_ASSERT_FALSE(is_rpi_powered());
    TEST_ASSERT_TRUE(power_is_restart_pending());

    /* Hibernation must be blocked while waiting for the 1s power-cycle restart. */
    TEST_ASSERT_FALSE(hibernate_can_enter());
    TEST_ASSERT_TRUE((hibernate_get_block_flags() & HIBERNATE_BLOCK_RESTART_PENDING) != 0);
    TEST_ASSERT_EQUAL_INT(PICO_ERROR_INVALID_STATE, hibernate_enter());
}

static void test_reboot_completes_after_one_second_via_power_process_task(void) {
    boot_pi_to_on_state();
    TEST_ASSERT_TRUE(request_shutdown(true, ACTION_REASON_EXTERNAL_REBOOT));

    /* Power cut at t = 2s, executed in thread mode. */
    mock_pico_advance_time_us(2000000);
    power_process_task();
    TEST_ASSERT_EQUAL_UINT8(STATE_OFF, current_rpi_state);
    TEST_ASSERT_TRUE(power_is_restart_pending());

    /* At +500ms, restart must still be pending and main loop task must be a no-op. */
    mock_pico_advance_time_us(500000);
    power_process_task();
    TEST_ASSERT_EQUAL_UINT8(STATE_OFF, current_rpi_state);
    TEST_ASSERT_TRUE(power_is_restart_pending());

    /* At +1000ms, timer callback marks restart due without calling sleep in ISR. */
    mock_pico_advance_time_us(500000);
    TEST_ASSERT_EQUAL_UINT32(0, mock_pico_get_sleep_in_isr_count());
    TEST_ASSERT_EQUAL_UINT8(STATE_OFF, current_rpi_state);

    /* Main loop dispatches the reboot startup in thread mode. */
    power_process_task();
    TEST_ASSERT_FALSE(power_is_restart_pending());
    TEST_ASSERT_EQUAL_UINT8(STATE_STARTING, current_rpi_state);
    TEST_ASSERT_TRUE(is_rpi_powered());
    TEST_ASSERT_EQUAL_HEX8(ACTION_REASON_REBOOT, (get_action_reason() >> 4) & 0x0F);
}

static void test_vin_recovery_polling_blocked_during_power_cycle_interval(void) {
    boot_pi_to_on_state();
    fake_recovery_voltage = 100; /* 10.0V */
    power_restore_vin_recoverable_after_hibernate(true);

    TEST_ASSERT_TRUE(request_shutdown(true, ACTION_REASON_EXTERNAL_REBOOT));
    mock_pico_advance_time_us(2000000);
    power_process_task();
    TEST_ASSERT_TRUE(power_is_restart_pending());

    /* Even with VIN >= Vrec, polling must not short-circuit the 1s discharge wait. */
    int rc = power_source_polling();
    TEST_ASSERT_EQUAL_INT(PI_NOT_POWERED, rc);
    TEST_ASSERT_EQUAL_UINT8(STATE_OFF, current_rpi_state);
    TEST_ASSERT_TRUE(power_is_restart_pending());
}

static void test_early_manual_startup_cancels_pending_power_cycle_timer(void) {
    boot_pi_to_on_state();
    TEST_ASSERT_TRUE(request_shutdown(true, ACTION_REASON_EXTERNAL_REBOOT));
    mock_pico_advance_time_us(2000000);
    power_process_task();
    TEST_ASSERT_TRUE(power_is_restart_pending());

    /* User manually clicks button to start early. */
    TEST_ASSERT_TRUE(request_startup(ACTION_REASON_BUTTON_CLICK));
    TEST_ASSERT_FALSE(power_is_restart_pending());
    TEST_ASSERT_EQUAL_UINT8(STATE_STARTING, current_rpi_state);
    TEST_ASSERT_EQUAL_HEX8(ACTION_REASON_BUTTON_CLICK, (get_action_reason() >> 4) & 0x0F);

    /* Advancing past the cancelled 1s window must not overwrite the startup reason. */
    mock_pico_advance_time_us(2000000);
    power_process_task();
    TEST_ASSERT_EQUAL_HEX8(ACTION_REASON_BUTTON_CLICK, (get_action_reason() >> 4) & 0x0F);
}

static void test_alarm_pool_exhaustion_falls_back_to_immediate_restart(void) {
    boot_pi_to_on_state();
    TEST_ASSERT_TRUE(request_shutdown(true, ACTION_REASON_MISSED_HEARTBEAT));

    /* Fire power_off_callback, then exhaust alarm pool while power_process_task() runs restart_after_power_cut(). */
    mock_pico_advance_time_us(2000000);
    mock_pico_set_alarm_pool_full(true);
    power_process_task();
    mock_pico_set_alarm_pool_full(false);

    /* Immediate fallback recovers the reboot inside the same power_process_task() call. */
    TEST_ASSERT_EQUAL_UINT32(0, mock_pico_get_sleep_in_isr_count());
    TEST_ASSERT_FALSE(power_is_restart_pending());
    TEST_ASSERT_EQUAL_UINT8(STATE_STARTING, current_rpi_state);
    TEST_ASSERT_EQUAL_HEX8(ACTION_REASON_REBOOT, (get_action_reason() >> 4) & 0x0F);
}

static void test_failed_reboot_startup_unblocks_hibernation(void) {
    boot_pi_to_on_state();
    TEST_ASSERT_TRUE(request_shutdown(true, ACTION_REASON_EXTERNAL_REBOOT));
    mock_pico_advance_time_us(2000000);
    power_process_task();
    TEST_ASSERT_TRUE(power_is_restart_pending());

    /* Drop both power rails before the 1s reboot completes. */
    get_vusb_mv_fake.return_val = 0;
    get_vin_mv_fake.return_val = 0;

    mock_pico_advance_time_us(1000000);
    power_process_task();

    TEST_ASSERT_EQUAL_UINT8(STATE_OFF, current_rpi_state);
    TEST_ASSERT_FALSE(power_is_restart_pending());
    TEST_ASSERT_TRUE(hibernate_can_enter());
}

static void test_pending_button_event_blocks_hibernation(void) {
    button_has_pending_event_fake.return_val = true;
    TEST_ASSERT_FALSE(hibernate_can_enter());
    TEST_ASSERT_TRUE((hibernate_get_block_flags() & HIBERNATE_BLOCK_GPIO_ACTIVE) != 0);
}

static void test_pending_ts_alert_blocks_hibernation(void) {
    ts_has_pending_alert_fake.return_val = true;
    TEST_ASSERT_FALSE(hibernate_can_enter());
    TEST_ASSERT_TRUE((hibernate_get_block_flags() & HIBERNATE_BLOCK_GPIO_ACTIVE) != 0);
}

static void test_heartbeat_missed_is_deferred_out_of_timer_isr(void) {
    extern uint8_t heartbeat_missing_count;
    fake_watchdog = 1;
    boot_pi_to_on_state();

    /* First 60s missed heartbeat is latched in ISR, counted only in power_process_task(). */
    mock_pico_advance_time_us(60000000);
    TEST_ASSERT_EQUAL_UINT8(0, heartbeat_missing_count);
    TEST_ASSERT_EQUAL_UINT8(STATE_ON, current_rpi_state);

    power_process_task();
    TEST_ASSERT_EQUAL_UINT8(1, heartbeat_missing_count);
    TEST_ASSERT_EQUAL_UINT8(STATE_ON, current_rpi_state);

    /* Second 60s missed heartbeat exceeds allowed=1; shutdown occurs in thread mode, not ISR. */
    mock_pico_advance_time_us(60000000);
    TEST_ASSERT_EQUAL_UINT8(1, heartbeat_missing_count);
    TEST_ASSERT_EQUAL_UINT8(STATE_ON, current_rpi_state);

    power_process_task();
    TEST_ASSERT_EQUAL_UINT8(0, heartbeat_missing_count);
    TEST_ASSERT_EQUAL_UINT8(STATE_STOPPING, current_rpi_state);
    TEST_ASSERT_EQUAL_HEX8(ACTION_REASON_MISSED_HEARTBEAT, get_action_reason() & 0x0F);
}

static void test_heartbeat_arrival_clears_pending_missed_heartbeat_flag(void) {
    extern uint8_t heartbeat_missing_count;
    fake_watchdog = 1;
    boot_pi_to_on_state();

    mock_pico_advance_time_us(60000000);
    reset_heatbeat_checking_timer();
    power_process_task();

    TEST_ASSERT_EQUAL_UINT8(0, heartbeat_missing_count);
    TEST_ASSERT_EQUAL_UINT8(STATE_ON, current_rpi_state);
}

static void test_low_voltage_shutdown_blocked_outside_state_on(void) {
    boot_pi_to_on_state();
    fake_ps_priority = POWER_SOURCE_PRIORITY_VIN;
    fake_low_voltage = 110; /* 11.0V */
    get_vin_mv_fake.return_val = 9500; /* below 11.0V */
    get_vusb_mv_fake.return_val = 0;

    /* During shutdown (STATE_STOPPING), low VIN must NOT latch vin_recoverable or re-request shutdown */
    TEST_ASSERT_TRUE(request_shutdown(false, ACTION_REASON_BUTTON_CLICK));
    TEST_ASSERT_EQUAL_UINT8(STATE_STOPPING, current_rpi_state);
    for (int i = 0; i < 15; i++) {
        TEST_ASSERT_NOT_EQUAL(POWER_LOW_SHUTDOWN, power_source_polling());
    }
    TEST_ASSERT_FALSE(power_is_vin_recoverable());

    /* Also in STATE_STARTING */
    power_clear_vin_recoverable();
    current_rpi_state = STATE_STARTING;
    for (int i = 0; i < 15; i++) {
        TEST_ASSERT_NOT_EQUAL(POWER_LOW_SHUTDOWN, power_source_polling());
    }
    TEST_ASSERT_FALSE(power_is_vin_recoverable());

    /* Once in STATE_ON, sustained low VIN triggers POWER_LOW_SHUTDOWN and sets vin_recoverable */
    current_rpi_state = STATE_ON;
    int rc = POWERED_BY_VIN_NO_ACTION;
    for (int i = 0; i < 15; i++) {
        rc = power_source_polling();
        if (rc == POWER_LOW_SHUTDOWN) {
            break;
        }
    }
    TEST_ASSERT_EQUAL_INT(POWER_LOW_SHUTDOWN, rc);
    TEST_ASSERT_TRUE(power_is_vin_recoverable());
    TEST_ASSERT_EQUAL_UINT8(STATE_STOPPING, current_rpi_state);
}

static void test_hibernate_clears_scratch_when_configure_wakeup_state_fails(void) {
    mock_pico_set_powman_configure_valid(false);

    int rc = hibernate_enter();

    TEST_ASSERT_EQUAL_INT(PICO_ERROR_INVALID_STATE, rc);
    TEST_ASSERT_EQUAL_HEX32(0u, powman_hw->scratch[0]);
}

static void test_hibernate_restores_stdio_and_usb_when_set_power_state_fails(void) {
    mock_pico_set_powman_set_power_state_rc(PICO_ERROR_GENERIC);
    tud_connect_fake.return_val = true;

    int rc = hibernate_enter();

    TEST_ASSERT_EQUAL_INT(PICO_ERROR_GENERIC, rc);
    TEST_ASSERT_EQUAL_HEX32(0u, powman_hw->scratch[0]);
    TEST_ASSERT_EQUAL_UINT(1, stdio_init_all_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, tud_connect_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, watchdog_disable_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, watchdog_enable_fake.call_count);
    TEST_ASSERT_EQUAL_UINT32(WP5_HW_WATCHDOG_TIMEOUT_MS, watchdog_enable_fake.arg0_val);
    TEST_ASSERT_TRUE(watchdog_enable_fake.arg1_val);
}

static void test_hibernate_disables_watchdog_only_after_validation_and_re_enables_on_failure(void) {
    mock_pico_set_powman_configure_valid(false);
    TEST_ASSERT_EQUAL_INT(PICO_ERROR_INVALID_STATE, hibernate_enter());
    TEST_ASSERT_EQUAL_UINT(0, watchdog_disable_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, watchdog_enable_fake.call_count);
    TEST_ASSERT_TRUE(watchdog_update_fake.call_count >= 1);

    RESET_FAKE(watchdog_enable);
    RESET_FAKE(watchdog_disable);
    RESET_FAKE(watchdog_update);
    set_active_low_wake_lines_idle();
    mock_pico_set_powman_configure_valid(true);
    mock_pico_set_powman_set_power_state_rc(PICO_ERROR_GENERIC);

    TEST_ASSERT_EQUAL_INT(PICO_ERROR_GENERIC, hibernate_enter());
    TEST_ASSERT_EQUAL_UINT(1, watchdog_disable_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, watchdog_enable_fake.call_count);
    TEST_ASSERT_EQUAL_UINT32(WP5_HW_WATCHDOG_TIMEOUT_MS, watchdog_enable_fake.arg0_val);
    TEST_ASSERT_TRUE(watchdog_enable_fake.arg1_val);
}

static void test_zero_pulse_interval_clamps_to_one_second(void) {
    fake_pulse_interval = 0;

    TEST_ASSERT_EQUAL_INT64(1000000, rpi_off_intermittent_task_callback(0, NULL));

    schedule_rpi_off_intermittent_task();
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());

    /* Should NOT fire before 1s */
    mock_pico_advance_time_us(999000ULL);
    TEST_ASSERT_EQUAL_UINT(0, control_led_fake.call_count);
}

static void test_failover_and_watchdog_counters_saturate_and_persist_in_scratch1(void) {
    /* Initial boot from POWER_MODE_NONE must NOT increment failover_count */
    fake_ps_priority = POWER_SOURCE_PRIORITY_VUSB;
    get_vusb_mv_fake.return_val = 5000;
    get_vin_mv_fake.return_val = 12000;
    TEST_ASSERT_TRUE(power_control_pi_power(true));
    TEST_ASSERT_EQUAL_UINT8(POWER_MODE_VUSB, get_power_mode());
    TEST_ASSERT_EQUAL_UINT8(0, power_get_failover_count());

    /* VUSB -> VIN transition increments failover_count */
    get_vusb_mv_fake.return_val = 0;
    get_vin_mv_fake.return_val = 12000;
    (void)power_source_polling();
    TEST_ASSERT_EQUAL_UINT8(POWER_MODE_VIN, get_power_mode());
    TEST_ASSERT_EQUAL_UINT8(1, power_get_failover_count());

    /* VIN -> VUSB transition increments again */
    get_vusb_mv_fake.return_val = 5000;
    (void)power_source_polling();
    TEST_ASSERT_EQUAL_UINT8(POWER_MODE_VUSB, get_power_mode());
    TEST_ASSERT_EQUAL_UINT8(2, power_get_failover_count());

    /* Saturation at 255 */
    power_restore_telemetry_after_hibernate(255, 254);
    get_vusb_mv_fake.return_val = 0;
    (void)power_source_polling();
    TEST_ASSERT_EQUAL_UINT8(255, power_get_failover_count());

    /* Watchdog reset counter increments on ACTION_REASON_MISSED_HEARTBEAT and saturates */
    current_rpi_state = STATE_ON;
    TEST_ASSERT_TRUE(request_shutdown(true, ACTION_REASON_MISSED_HEARTBEAT));
    TEST_ASSERT_EQUAL_UINT8(255, power_get_watchdog_reset_count());
    current_rpi_state = STATE_ON;
    TEST_ASSERT_TRUE(request_shutdown(true, ACTION_REASON_MISSED_HEARTBEAT));
    TEST_ASSERT_EQUAL_UINT8(255, power_get_watchdog_reset_count());

    /* Save across hibernate_enter() -> powman_hw->scratch[1] -> hibernate_init() */
    power_restore_telemetry_after_hibernate(12, 34);
    current_rpi_state = STATE_OFF;
    mock_pico_set_gpio_state(13, false); /* GPIO_PI_POWER_CTRL */
    set_active_low_wake_lines_idle();
    mock_pico_set_powman_configure_valid(true);
    mock_pico_set_powman_set_power_state_rc(PICO_ERROR_GENERIC);
    TEST_ASSERT_EQUAL_INT(PICO_ERROR_GENERIC, hibernate_enter());
    /* Failed entry clears scratch[1] */
    TEST_ASSERT_EQUAL_HEX32(0u, powman_hw->scratch[1]);

    /* Valid hibernation resume restores counters from scratch[1] */
    powman_hw->scratch[0] = 0xA55A0000u;
    powman_hw->scratch[1] = 0x5A0000u | (12u << 8) | 34u;
    power_restore_telemetry_after_hibernate(0, 0);
    hibernate_init();
    TEST_ASSERT_EQUAL_UINT8(12, power_get_failover_count());
    TEST_ASSERT_EQUAL_UINT8(34, power_get_watchdog_reset_count());

    /* Cold reset (invalid scratch[0]) resets counters to 0 */
    powman_hw->scratch[0] = 0;
    powman_hw->scratch[1] = 0x5A0000u | (12u << 8) | 34u;
    hibernate_init();
    TEST_ASSERT_EQUAL_UINT8(0, power_get_failover_count());
    TEST_ASSERT_EQUAL_UINT8(0, power_get_watchdog_reset_count());
}

static void test_low_voltage_debounce_zero_vs_multi_tick(void) {
    fake_ps_priority = POWER_SOURCE_PRIORITY_VIN;
    fake_low_voltage = 100; /* 10.0 V */
    fake_voltage_confirm_count = 0;
    get_vusb_mv_fake.return_val = 0;
    get_vin_mv_fake.return_val = 9000;
    mock_pico_set_gpio_state(13, true); /* GPIO_PI_POWER_CTRL */
    current_rpi_state = STATE_ON;

    /* debounce = 0 -> immediate shutdown on first low tick */
    fake_low_voltage_debounce = 0;
    TEST_ASSERT_EQUAL_INT(POWER_LOW_SHUTDOWN, power_source_polling());

    /* debounce = 3 -> ignores 2 low ticks, resets on recovery, shuts down on 3 consecutive */
    current_rpi_state = STATE_ON;
    power_low_counter = 0;
    fake_low_voltage_debounce = 3;
    TEST_ASSERT_EQUAL_INT(POWER_LOW_PENDING, power_source_polling());
    TEST_ASSERT_EQUAL_INT(POWER_LOW_PENDING, power_source_polling());
    /* Recover for 1 tick -> resets counter */
    get_vin_mv_fake.return_val = 12000;
    TEST_ASSERT_EQUAL_INT(POWERED_BY_VIN_NO_ACTION, power_source_polling());
    /* Now 3 consecutive low ticks required */
    get_vin_mv_fake.return_val = 9000;
    TEST_ASSERT_EQUAL_INT(POWER_LOW_PENDING, power_source_polling());
    TEST_ASSERT_EQUAL_INT(POWER_LOW_PENDING, power_source_polling());
    TEST_ASSERT_EQUAL_INT(POWER_LOW_SHUTDOWN, power_source_polling());
}

static void test_early_power_cut_debounce_and_reboot_preservation(void) {
    fake_ps_priority = POWER_SOURCE_PRIORITY_VUSB;
    fake_power_cut_delay = 15;
    get_vusb_mv_fake.return_val = 5000;
    mock_pico_set_gpio_state(13, true); /* GPIO_PI_POWER_CTRL */
    mock_pico_set_gpio_state(11, true); /* GPIO_PI_HAS_3V3 */
    current_rpi_state = STATE_ON;

    /* earlyPowerCut = 0 -> stays powered even when GP11 is low */
    fake_early_power_cut = 0;
    TEST_ASSERT_TRUE(request_shutdown(true, ACTION_REASON_EXTERNAL_REBOOT));
    mock_pico_set_gpio_state(11, false);
    TEST_ASSERT_EQUAL_INT(POWERED_BY_VUSB_NO_ACTION, power_source_polling());
    TEST_ASSERT_EQUAL_INT(POWERED_BY_VUSB_NO_ACTION, power_source_polling());
    TEST_ASSERT_EQUAL_UINT8(STATE_STOPPING, current_rpi_state);

    /* earlyPowerCut = 1 -> ignores 1 low tick, resets on HIGH, cuts early after 2 consecutive LOW */
    fake_early_power_cut = 1;
    mock_pico_set_gpio_state(11, false);
    TEST_ASSERT_EQUAL_INT(POWERED_BY_VUSB_NO_ACTION, power_source_polling());
    TEST_ASSERT_EQUAL_UINT8(STATE_STOPPING, current_rpi_state);

    mock_pico_set_gpio_state(11, true); /* glitch recovery */
    TEST_ASSERT_EQUAL_INT(POWERED_BY_VUSB_NO_ACTION, power_source_polling());
    TEST_ASSERT_EQUAL_UINT8(STATE_STOPPING, current_rpi_state);

    mock_pico_set_gpio_state(11, false);
    TEST_ASSERT_EQUAL_INT(POWERED_BY_VUSB_NO_ACTION, power_source_polling());
    TEST_ASSERT_EQUAL_UINT8(STATE_STOPPING, current_rpi_state);
    TEST_ASSERT_EQUAL_INT(PI_NOT_POWERED, power_source_polling());
    TEST_ASSERT_EQUAL_UINT8(STATE_OFF, current_rpi_state);
    /* Reboot restart_after_power_cut() callback must still have been preserved! */
    TEST_ASSERT_TRUE(power_is_restart_pending());

    /* earlyPowerCut = 1 with GP11 staying HIGH obeys CONF_POWER_CUT_DELAY */
    mock_pico_reset();
    fake_power_cut_delay = 2;
    fake_early_power_cut = 1;
    mock_pico_set_gpio_state(13, true); /* GPIO_PI_POWER_CTRL */
    mock_pico_set_gpio_state(11, true); /* GPIO_PI_HAS_3V3 */
    current_rpi_state = STATE_ON;
    TEST_ASSERT_TRUE(request_shutdown(false, ACTION_REASON_EXTERNAL_SHUTDOWN));
    TEST_ASSERT_EQUAL_INT(POWERED_BY_VUSB_NO_ACTION, power_source_polling());
    TEST_ASSERT_EQUAL_UINT8(STATE_STOPPING, current_rpi_state);
    mock_pico_advance_time_us(1999000ULL);
    power_process_task();
    TEST_ASSERT_EQUAL_UINT8(STATE_STOPPING, current_rpi_state);
    mock_pico_advance_time_us(1000ULL);
    power_process_task();
    TEST_ASSERT_EQUAL_UINT8(STATE_OFF, current_rpi_state);
}

static void test_power_init_warm_reboot_handoff_preserves_gp13_gp12_state_and_reason(void) {
    mock_pico_reset();
    mock_pico_set_gpio_state(GPIO_PI_POWER_CTRL, true);
    mock_pico_set_gpio_state(GPIO_DCDC_ENABLE, true);
    fake_ps_priority = POWER_SOURCE_PRIORITY_VUSB;
    fake_pulse_interval = 5;

    warm_reboot_was_handoff_fake.return_val = true;
    warm_reboot_gp13_preserved_fake.return_val = true;
    warm_reboot_gp12_preserved_fake.return_val = true;
    warm_reboot_rpi_was_on_fake.return_val = true;
    warm_reboot_saved_power_mode_fake.return_val = POWER_MODE_VIN;
    warm_reboot_has_action_reason_fake.return_val = true;
    warm_reboot_saved_action_reason_fake.return_val = 0x8A;

    power_restore_warm_handoff_early();
    TEST_ASSERT_EQUAL_UINT8(STATE_ON, current_rpi_state);
    TEST_ASSERT_EQUAL_UINT8(POWER_MODE_VIN, get_power_mode());
    TEST_ASSERT_EQUAL_HEX8(0x8A, get_action_reason());

    power_init();

    TEST_ASSERT_TRUE(mock_pico_get_gpio_state(GPIO_PI_POWER_CTRL));
    TEST_ASSERT_TRUE(mock_pico_get_gpio_state(GPIO_DCDC_ENABLE));
    TEST_ASSERT_EQUAL_UINT8(STATE_ON, current_rpi_state);
    TEST_ASSERT_EQUAL_UINT8(POWER_MODE_VIN, get_power_mode());
    TEST_ASSERT_EQUAL_HEX8(0x8A, get_action_reason());
    TEST_ASSERT_EQUAL_UINT(1u, mock_pico_active_alarm_count());
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_dcdc_enable_in_isr_does_not_sleep);
    RUN_TEST(test_reboot_power_cycle_uses_timer_not_isr_sleep_and_blocks_hibernate);
    RUN_TEST(test_reboot_completes_after_one_second_via_power_process_task);
    RUN_TEST(test_vin_recovery_polling_blocked_during_power_cycle_interval);
    RUN_TEST(test_early_manual_startup_cancels_pending_power_cycle_timer);
    RUN_TEST(test_alarm_pool_exhaustion_falls_back_to_immediate_restart);
    RUN_TEST(test_failed_reboot_startup_unblocks_hibernation);
    RUN_TEST(test_pending_button_event_blocks_hibernation);
    RUN_TEST(test_pending_ts_alert_blocks_hibernation);
    RUN_TEST(test_heartbeat_missed_is_deferred_out_of_timer_isr);
    RUN_TEST(test_heartbeat_arrival_clears_pending_missed_heartbeat_flag);
    RUN_TEST(test_low_voltage_shutdown_blocked_outside_state_on);
    RUN_TEST(test_hibernate_clears_scratch_when_configure_wakeup_state_fails);
    RUN_TEST(test_hibernate_restores_stdio_and_usb_when_set_power_state_fails);
    RUN_TEST(test_hibernate_disables_watchdog_only_after_validation_and_re_enables_on_failure);
    RUN_TEST(test_zero_pulse_interval_clamps_to_one_second);
    RUN_TEST(test_failover_and_watchdog_counters_saturate_and_persist_in_scratch1);
    RUN_TEST(test_low_voltage_debounce_zero_vs_multi_tick);
    RUN_TEST(test_early_power_cut_debounce_and_reboot_preservation);
    RUN_TEST(test_power_init_warm_reboot_handoff_preserves_gp13_gp12_state_and_reason);
    return UNITY_END();
}
