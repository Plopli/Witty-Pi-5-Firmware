#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "action_scheduler.h"
#include "conf.h"
#include "i2c.h"
#include "log.h"
#include "main.h"
#include "power.h"
#include "rtc.h"
#include "ts.h"

DEFINE_FFF_GLOBALS;

uint8_t current_rpi_state = STATE_OFF;

FAKE_VALUE_FUNC(uint8_t, rtc_get_alarm_type);
FAKE_VALUE_FUNC(bool, request_startup, uint8_t);
FAKE_VALUE_FUNC(bool, request_shutdown, bool, uint8_t);
FAKE_VALUE_FUNC(bool, can_vin_turn_off_rpi);
FAKE_VALUE_FUNC(bool, can_temperature_turn_off_rpi);
FAKE_VALUE_FUNC(bool, can_cur_time_turn_off_rpi);
FAKE_VALUE_FUNC(int, power_source_polling);
FAKE_VALUE_FUNC(bool, i2c_is_file_transfer_active);

static uint8_t fake_alarm1_second;
static uint8_t fake_alarm2_second;
static uint8_t fake_below_temp_action;
static uint8_t fake_over_temp_action;

static bool startup_was_in_isr;
static bool shutdown_was_in_isr;
static bool polling_was_in_isr;

static bool record_startup_context(uint8_t reason) {
    (void)reason;
    startup_was_in_isr = mock_pico_is_in_isr();
    return true;
}

static bool record_shutdown_context(bool restart, uint8_t reason) {
    (void)restart;
    (void)reason;
    shutdown_was_in_isr = mock_pico_is_in_isr();
    return true;
}

static int record_polling_context(void) {
    polling_was_in_isr = mock_pico_is_in_isr();
    return PI_NOT_POWERED;
}

uint8_t conf_get(const char *key) {
    if (strcmp(key, CONF_ALARM1_SECOND) == 0) return fake_alarm1_second;
    if (strcmp(key, CONF_ALARM2_SECOND) == 0) return fake_alarm2_second;
    if (strcmp(key, CONF_BELOW_TEMP_ACTION) == 0) return fake_below_temp_action;
    if (strcmp(key, CONF_OVER_TEMP_ACTION) == 0) return fake_over_temp_action;
    return 0;
}

void debug_log(const char *fmt, ...) {
    (void)fmt;
}

void setUp(void) {
    mock_pico_reset();
    current_rpi_state = STATE_OFF;
    fake_alarm1_second = 0;
    fake_alarm2_second = 0;
    fake_below_temp_action = TEMP_ACTION_NONE;
    fake_over_temp_action = TEMP_ACTION_NONE;
    startup_was_in_isr = true;
    shutdown_was_in_isr = true;
    polling_was_in_isr = true;

    RESET_FAKE(rtc_get_alarm_type);
    RESET_FAKE(request_startup);
    RESET_FAKE(request_shutdown);
    RESET_FAKE(can_vin_turn_off_rpi);
    RESET_FAKE(can_temperature_turn_off_rpi);
    RESET_FAKE(can_cur_time_turn_off_rpi);
    RESET_FAKE(power_source_polling);
    RESET_FAKE(i2c_is_file_transfer_active);
    FFF_RESET_HISTORY();

    request_startup_fake.custom_fake = record_startup_context;
    request_shutdown_fake.custom_fake = record_shutdown_context;
    power_source_polling_fake.custom_fake = record_polling_context;

    action_scheduler_init();
}

void tearDown(void) {
}

static void test_scheduled_shutdown_is_deferred_out_of_timer_isr(void) {
    current_rpi_state = STATE_ON;
    fake_alarm2_second = 0x05; /* 5s in BCD */
    rtc_get_alarm_type_fake.return_val = ALARM_TYPE_SHUTDOWN;

    rtc_alarm_occuried_callback();
    TEST_ASSERT_EQUAL_UINT(0, request_shutdown_fake.call_count);

    mock_pico_advance_time_us(5000000);
    TEST_ASSERT_EQUAL_UINT(0, request_shutdown_fake.call_count);

    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(1, request_shutdown_fake.call_count);
    TEST_ASSERT_FALSE(shutdown_was_in_isr);
    TEST_ASSERT_FALSE(request_shutdown_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT8(ACTION_REASON_ALARM2, request_shutdown_fake.arg1_val);
}

static void test_scheduled_startup_is_deferred_and_blocks_hibernate_until_run(void) {
    fake_alarm1_second = 0x03; /* 3s in BCD */
    rtc_get_alarm_type_fake.return_val = ALARM_TYPE_STARTUP;

    rtc_alarm_occuried_callback();
    TEST_ASSERT_TRUE(action_scheduler_has_pending_startup());
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);

    /* Timer expires in ISR: startup still pending until main loop runs it. */
    mock_pico_advance_time_us(3000000);
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);
    TEST_ASSERT_TRUE(action_scheduler_has_pending_startup());

    action_scheduler_process_task();
    TEST_ASSERT_FALSE(action_scheduler_has_pending_startup());
    TEST_ASSERT_EQUAL_UINT(1, request_startup_fake.call_count);
    TEST_ASSERT_FALSE(startup_was_in_isr);
    TEST_ASSERT_EQUAL_UINT8(ACTION_REASON_ALARM1, request_startup_fake.arg0_val);
}

static void test_scheduled_startup_postpones_and_retries_in_thread_mode(void) {
    fake_alarm1_second = 0x01;
    rtc_get_alarm_type_fake.return_val = ALARM_TYPE_STARTUP;
    can_vin_turn_off_rpi_fake.return_val = true;

    rtc_alarm_occuried_callback();
    mock_pico_advance_time_us(1000000);

    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);
    /* Postponed 60s retry should allow hibernation while waiting. */
    TEST_ASSERT_FALSE(action_scheduler_has_pending_startup());

    can_vin_turn_off_rpi_fake.return_val = false;
    mock_pico_advance_time_us(60000000);
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);

    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(1, request_startup_fake.call_count);
    TEST_ASSERT_FALSE(startup_was_in_isr);
    TEST_ASSERT_EQUAL_UINT8(ACTION_REASON_ALARM1, request_startup_fake.arg0_val);
}

static void test_temp_startup_retry_is_deferred_out_of_timer_isr(void) {
    fake_over_temp_action = TEMP_ACTION_STARTUP;
    can_cur_time_turn_off_rpi_fake.return_val = true;

    ts_over_temperature_callback();
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);

    /* Unblock schedule and advance 60s so retry timer fires in ISR. */
    can_cur_time_turn_off_rpi_fake.return_val = false;
    mock_pico_advance_time_us(60000000);
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);

    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(1, request_startup_fake.call_count);
    TEST_ASSERT_FALSE(startup_was_in_isr);
    TEST_ASSERT_EQUAL_UINT8(ACTION_REASON_OVER_TEMPERATURE, request_startup_fake.arg0_val);
}

static void test_voltage_check_is_deferred_and_cancels_postponed_retry(void) {
    /* Arm a postponed below-temp startup retry. */
    fake_below_temp_action = TEMP_ACTION_STARTUP;
    can_vin_turn_off_rpi_fake.return_val = true;
    ts_below_temperature_callback();
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());

    action_scheduler_start_voltage_check();
    TEST_ASSERT_EQUAL_UINT(2, mock_pico_active_alarm_count());

    /* Advance 1s so voltage_check_callback fires in ISR. */
    mock_pico_advance_time_us(1000000);
    TEST_ASSERT_EQUAL_UINT(0, power_source_polling_fake.call_count);

    /* Simulate VIN recovery startup cancelling the postponed temperature retry. */
    power_source_polling_fake.custom_fake = NULL;
    power_source_polling_fake.return_val = POWER_RECOVER_STARTUP;
    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(1, power_source_polling_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());

    /* Advancing 60s must not trigger the cancelled below-temp retry. */
    can_vin_turn_off_rpi_fake.return_val = false;
    mock_pico_advance_time_us(60000000);
    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);
}

static void test_new_rtc_alarm_clears_previous_pending_flags(void) {
    fake_alarm1_second = 0x01;
    rtc_get_alarm_type_fake.return_val = ALARM_TYPE_STARTUP;
    rtc_alarm_occuried_callback();
    mock_pico_advance_time_us(1000000);

    /* Before main loop drains startup_alarm_due, a shutdown alarm arrives. */
    current_rpi_state = STATE_ON;
    fake_alarm2_second = 0x02;
    rtc_get_alarm_type_fake.return_val = ALARM_TYPE_SHUTDOWN;
    rtc_alarm_occuried_callback();

    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, request_shutdown_fake.call_count);

    mock_pico_advance_time_us(2000000);
    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, request_shutdown_fake.call_count);
}

static void test_default_on_immediate_and_disabled_modes(void) {
    action_scheduler_arm_default_on(255);
    TEST_ASSERT_FALSE(action_scheduler_has_pending_startup());
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);

    action_scheduler_arm_default_on(0);
    TEST_ASSERT_FALSE(action_scheduler_has_pending_startup());
    TEST_ASSERT_EQUAL_UINT(0, mock_pico_active_alarm_count());
    TEST_ASSERT_EQUAL_UINT(1, request_startup_fake.call_count);
    TEST_ASSERT_EQUAL_UINT8(ACTION_REASON_POWER_CONNECTED, request_startup_fake.arg0_val);
}

static void test_default_on_countdown_is_non_blocking_and_fires_at_deadline(void) {
    uint64_t slept_before = mock_pico_get_sleep_us_total();

    action_scheduler_arm_default_on(5);

    TEST_ASSERT_EQUAL_UINT64(slept_before, mock_pico_get_sleep_us_total());
    TEST_ASSERT_TRUE(action_scheduler_has_pending_startup());
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);

    mock_pico_advance_time_us(4999000ULL);
    action_scheduler_process_task();
    TEST_ASSERT_TRUE(action_scheduler_has_pending_startup());
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);

    mock_pico_advance_time_us(1000ULL);
    action_scheduler_process_task();
    TEST_ASSERT_FALSE(action_scheduler_has_pending_startup());
    TEST_ASSERT_EQUAL_UINT(1, request_startup_fake.call_count);
    TEST_ASSERT_EQUAL_UINT8(ACTION_REASON_POWER_CONNECTED, request_startup_fake.arg0_val);
}

static void test_default_on_cancels_when_rpi_leaves_state_off(void) {
    action_scheduler_arm_default_on(5);
    TEST_ASSERT_TRUE(action_scheduler_has_pending_startup());

    current_rpi_state = STATE_ON;
    mock_pico_advance_time_us(1000000ULL);
    action_scheduler_process_task();

    TEST_ASSERT_FALSE(action_scheduler_has_pending_startup());
    mock_pico_advance_time_us(5000000ULL);
    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);
}

static void test_voltage_check_deferred_during_file_transfer_while_alarms_still_run(void) {
    /* Arm both periodic voltage check and a 1s startup alarm */
    action_scheduler_start_voltage_check();
    fake_alarm1_second = 0x01;
    rtc_get_alarm_type_fake.return_val = ALARM_TYPE_STARTUP;
    rtc_alarm_occuried_callback();

    i2c_is_file_transfer_active_fake.return_val = true;
    mock_pico_advance_time_us(1000000ULL);
    action_scheduler_process_task();

    /* Startup alarm must still execute immediately; voltage check must be deferred */
    TEST_ASSERT_EQUAL_UINT(1, request_startup_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, power_source_polling_fake.call_count);

    /* Once the transfer ends, the preserved pending voltage check runs immediately */
    i2c_is_file_transfer_active_fake.return_val = false;
    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(1, power_source_polling_fake.call_count);
}

static void test_zero_second_startup_alarm_fires_without_timer_and_clears_pending(void) {
    fake_alarm1_second = 0x00;
    rtc_get_alarm_type_fake.return_val = ALARM_TYPE_STARTUP;
    mock_pico_set_alarm_pool_full(true);

    rtc_alarm_occuried_callback();
    TEST_ASSERT_EQUAL_UINT(0, mock_pico_active_alarm_count());
    TEST_ASSERT_TRUE(action_scheduler_has_pending_startup());
    TEST_ASSERT_EQUAL_UINT(0, request_startup_fake.call_count);

    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(1, request_startup_fake.call_count);
    TEST_ASSERT_FALSE(startup_was_in_isr);
    TEST_ASSERT_EQUAL_UINT8(ACTION_REASON_ALARM1, request_startup_fake.arg0_val);
    TEST_ASSERT_FALSE(action_scheduler_has_pending_startup());
}

static void test_zero_second_shutdown_alarm_fires_without_timer(void) {
    current_rpi_state = STATE_ON;
    fake_alarm2_second = 0x00;
    rtc_get_alarm_type_fake.return_val = ALARM_TYPE_SHUTDOWN;
    mock_pico_set_alarm_pool_full(true);

    rtc_alarm_occuried_callback();
    TEST_ASSERT_EQUAL_UINT(0, mock_pico_active_alarm_count());
    TEST_ASSERT_EQUAL_UINT(0, request_shutdown_fake.call_count);

    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(1, request_shutdown_fake.call_count);
    TEST_ASSERT_FALSE(shutdown_was_in_isr);
    TEST_ASSERT_FALSE(request_shutdown_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT8(ACTION_REASON_ALARM2, request_shutdown_fake.arg1_val);
}

static void test_nonzero_alarm_arms_with_irqs_disabled_and_handles_zero_return(void) {
    /* Non-zero alarm arms inside an IRQ-disabled critical section and counts down */
    fake_alarm1_second = 0x02;
    rtc_get_alarm_type_fake.return_val = ALARM_TYPE_STARTUP;
    rtc_alarm_occuried_callback();
    TEST_ASSERT_TRUE(mock_pico_last_alarm_added_with_irqs_disabled());
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());
    TEST_ASSERT_TRUE(action_scheduler_has_pending_startup());

    mock_pico_advance_time_us(2000000ULL);
    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(1, request_startup_fake.call_count);
    TEST_ASSERT_FALSE(action_scheduler_has_pending_startup());

    /* If add_alarm_in_us() returns 0 (already due on RP2350), startup fires immediately */
    RESET_FAKE(request_startup);
    request_startup_fake.custom_fake = record_startup_context;
    mock_pico_set_alarm_return_zero(true);
    rtc_alarm_occuried_callback();
    TEST_ASSERT_TRUE(action_scheduler_has_pending_startup());
    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(1, request_startup_fake.call_count);
    TEST_ASSERT_FALSE(action_scheduler_has_pending_startup());

    /* Same fallback for shutdown alarm returning 0 */
    current_rpi_state = STATE_ON;
    fake_alarm2_second = 0x02;
    rtc_get_alarm_type_fake.return_val = ALARM_TYPE_SHUTDOWN;
    rtc_alarm_occuried_callback();
    action_scheduler_process_task();
    TEST_ASSERT_EQUAL_UINT(1, request_shutdown_fake.call_count);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_scheduled_shutdown_is_deferred_out_of_timer_isr);
    RUN_TEST(test_scheduled_startup_is_deferred_and_blocks_hibernate_until_run);
    RUN_TEST(test_scheduled_startup_postpones_and_retries_in_thread_mode);
    RUN_TEST(test_temp_startup_retry_is_deferred_out_of_timer_isr);
    RUN_TEST(test_voltage_check_is_deferred_and_cancels_postponed_retry);
    RUN_TEST(test_new_rtc_alarm_clears_previous_pending_flags);
    RUN_TEST(test_default_on_immediate_and_disabled_modes);
    RUN_TEST(test_default_on_countdown_is_non_blocking_and_fires_at_deadline);
    RUN_TEST(test_default_on_cancels_when_rpi_leaves_state_off);
    RUN_TEST(test_voltage_check_deferred_during_file_transfer_while_alarms_still_run);
    RUN_TEST(test_zero_second_startup_alarm_fires_without_timer_and_clears_pending);
    RUN_TEST(test_zero_second_shutdown_alarm_fires_without_timer);
    RUN_TEST(test_nonzero_alarm_arms_with_irqs_disabled_and_handles_zero_return);
    return UNITY_END();
}
