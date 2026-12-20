#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "rtc.h"
#include "i2c.h"
#include "conf.h"
#include "gpio.h"
#include "script.h"
#include "dst.h"
#include "main.h"
#include "log.h"
#include "util.h"
#include "pico/error.h"

DEFINE_FFF_GLOBALS;

extern int64_t sync_powman_timer_callback(alarm_id_t id, void *user_data);
extern void on_alarm_conf_changed(const char *key, uint8_t old_val, uint8_t new_val);

uint8_t current_rpi_state = STATE_OFF;

FAKE_VALUE_FUNC(int, i2c_read_from_slave, uint8_t, uint8_t, uint8_t *, uint32_t);
FAKE_VALUE_FUNC(int, i2c_write_to_slave, uint8_t, uint8_t, const uint8_t *, uint32_t);
FAKE_VALUE_FUNC(uint8_t, get_virtual_register, uint8_t);
FAKE_VALUE_FUNC(int8_t, set_virtual_register, uint8_t, uint8_t);

FAKE_VALUE_FUNC(uint8_t, conf_get, const char *);
FAKE_VALUE_FUNC(bool, is_startup_alarm_configured);
FAKE_VALUE_FUNC(bool, register_item_changed_callback, const char *, item_changed_callback_t);

FAKE_VALUE_FUNC(bool, gpio_register_callback, uint8_t, uint32_t, gpio_event_callback_t);
FAKE_VOID_FUNC(schedule_mark_processed_this_boot);

FAKE_VALUE_FUNC(bool, dst_get_standard_now, int64_t *);
FAKE_VALUE_FUNC(int64_t, dst_action_to_standard, int64_t);
FAKE_VALUE_FUNC(int64_t, dst_action_to_hardware_local, int64_t);
FAKE_VALUE_FUNC(bool, dst_process_due_transition);
FAKE_VALUE_FUNC(bool, i2c_is_file_transfer_active);

void debug_log(const char *fmt, ...) {
    (void)fmt;
}

static uint8_t fake_rtc_regs[7];
static uint8_t fake_alarm_day = 0x15;
static uint8_t fake_alarm_hour = 0x10;
static uint8_t fake_alarm_min = 0x00;
static uint8_t fake_alarm_sec = 0x00;
static int64_t fake_now_std = 0;
static int64_t fake_dst_offset = 0;

static int fake_rtc_i2c_read(uint8_t addr, uint8_t reg, uint8_t *dst, uint32_t len) {
    (void)addr;
    if (reg == 0 && len == 7) {
        memcpy(dst, fake_rtc_regs, 7);
        return 7;
    }
    return 0;
}

static uint8_t fake_conf_get(const char *key) {
    if (strcmp(key, CONF_ALARM1_DAY) == 0) return fake_alarm_day;
    if (strcmp(key, CONF_ALARM1_HOUR) == 0) return fake_alarm_hour;
    if (strcmp(key, CONF_ALARM1_MINUTE) == 0) return fake_alarm_min;
    if (strcmp(key, CONF_ALARM1_SECOND) == 0) return fake_alarm_sec;
    return 0;
}

static bool fake_dst_now(int64_t *now_std_out) {
    *now_std_out = fake_now_std;
    return true;
}

static int64_t fake_action_to_std(int64_t ts) {
    return ts - fake_dst_offset;
}

void setUp(void) {
    mock_pico_reset();
    current_rpi_state = STATE_OFF;
    fake_alarm_day = 0x15;
    fake_alarm_hour = 0x10;
    fake_alarm_min = 0x00;
    fake_alarm_sec = 0x00;
    fake_dst_offset = 0;

    /* 2026-06-15 08:00:00 (Monday, weekday bit 0x02) */
    fake_rtc_regs[0] = 0x00; /* sec */
    fake_rtc_regs[1] = 0x00; /* min */
    fake_rtc_regs[2] = 0x08; /* hour */
    fake_rtc_regs[3] = 0x02; /* wday */
    fake_rtc_regs[4] = 0x15; /* day */
    fake_rtc_regs[5] = 0x06; /* month */
    fake_rtc_regs[6] = 0x26; /* year */

    DateTime dt_now = {2026, 6, 15, 8, 0, 0, 1};
    fake_now_std = get_total_seconds(&dt_now);

    RESET_FAKE(i2c_read_from_slave);
    RESET_FAKE(i2c_write_to_slave);
    RESET_FAKE(get_virtual_register);
    RESET_FAKE(set_virtual_register);
    RESET_FAKE(conf_get);
    RESET_FAKE(is_startup_alarm_configured);
    RESET_FAKE(register_item_changed_callback);
    RESET_FAKE(gpio_register_callback);
    RESET_FAKE(schedule_mark_processed_this_boot);
    RESET_FAKE(dst_get_standard_now);
    RESET_FAKE(dst_action_to_standard);
    RESET_FAKE(dst_action_to_hardware_local);
    RESET_FAKE(dst_process_due_transition);
    RESET_FAKE(i2c_is_file_transfer_active);
    FFF_RESET_HISTORY();

    i2c_read_from_slave_fake.custom_fake = fake_rtc_i2c_read;
    conf_get_fake.custom_fake = fake_conf_get;
    dst_get_standard_now_fake.custom_fake = fake_dst_now;
    dst_action_to_standard_fake.custom_fake = fake_action_to_std;
    is_startup_alarm_configured_fake.return_val = true;
}

void tearDown(void) {
}

static void test_can_cur_time_turn_off_rpi_returns_false_when_alarm_unconfigured(void) {
    is_startup_alarm_configured_fake.return_val = false;
    fake_alarm_day = 0x00;

    TEST_ASSERT_FALSE(can_cur_time_turn_off_rpi());
    TEST_ASSERT_EQUAL_UINT(0, dst_get_standard_now_fake.call_count);
}

static void test_can_cur_time_turn_off_rpi_returns_false_when_scheduled_time_invalid(void) {
    fake_alarm_day = 0x99; /* Invalid day makes rtc_get_scheduled_time return false */

    TEST_ASSERT_FALSE(can_cur_time_turn_off_rpi());
}

static void test_can_cur_time_turn_off_rpi_uses_standard_timeline_with_dst(void) {
    /* Hardware RTC clock is at 08:30 EDT (UTC-4), standard time = 07:30 EST */
    DateTime now_std_dt = {2026, 6, 15, 7, 30, 0, 1};
    fake_now_std = get_total_seconds(&now_std_dt);
    fake_rtc_regs[1] = 0x30;
    fake_rtc_regs[2] = 0x08;
    fake_dst_offset = 3600; /* +1h DST active on wall clock */

    /* Startup alarm is set for 08:00 wall clock -> 07:00 standard (already passed! must NOT compare wall 08:00 vs std 07:30) */
    fake_alarm_day = 0x15;
    fake_alarm_hour = 0x08;
    fake_alarm_min = 0x00;

    /* Next occurrence at day 15 08:00 is skipped to next month (2026-07-15 08:00 -> 07:00 std), which IS in the future */
    TEST_ASSERT_TRUE(can_cur_time_turn_off_rpi());
    TEST_ASSERT_EQUAL_UINT(3, dst_action_to_standard_fake.call_count);
}

static void test_can_cur_time_turn_off_rpi_returns_false_when_state_on(void) {
    current_rpi_state = STATE_ON;

    TEST_ASSERT_FALSE(can_cur_time_turn_off_rpi());
}

static void test_rtc_get_time_rejects_i2c_error_short_read_and_bad_bcd(void) {
    DateTime dt = {0};

    RESET_FAKE(i2c_read_from_slave);
    i2c_read_from_slave_fake.return_val = PICO_ERROR_GENERIC;
    TEST_ASSERT_FALSE(rtc_get_time(&dt));

    i2c_read_from_slave_fake.return_val = 3;
    TEST_ASSERT_FALSE(rtc_get_time(&dt));

    i2c_read_from_slave_fake.custom_fake = fake_rtc_i2c_read;
    fake_rtc_regs[0] = 0x0F; /* invalid BCD nibble (0x0F) */
    TEST_ASSERT_FALSE(rtc_get_time(&dt));

    fake_rtc_regs[0] = 0x59;
    TEST_ASSERT_TRUE(rtc_get_time(&dt));
    TEST_ASSERT_EQUAL_INT(2026, dt.year);
    TEST_ASSERT_EQUAL_INT(6, dt.month);
    TEST_ASSERT_EQUAL_INT(15, dt.day);
    TEST_ASSERT_EQUAL_INT(8, dt.hour);
    TEST_ASSERT_EQUAL_INT(0, dt.min);
    TEST_ASSERT_EQUAL_INT(59, dt.sec);
}

static void test_rtc_set_time_requires_7_bytes_written_and_valid_year(void) {
    DateTime dt = {2026, 6, 15, 8, 30, 45, 1};

    i2c_write_to_slave_fake.return_val = PICO_ERROR_GENERIC;
    TEST_ASSERT_FALSE(rtc_set_time(&dt));

    i2c_write_to_slave_fake.return_val = 0;
    TEST_ASSERT_FALSE(rtc_set_time(&dt));

    i2c_write_to_slave_fake.return_val = 7;
    dt.year = 1999;
    TEST_ASSERT_FALSE(rtc_set_time(&dt));

    dt.year = 2026;
    TEST_ASSERT_TRUE(rtc_set_time(&dt));
}

static void test_timestamp_to_datetime_clamps_negative_to_2000_01_01(void) {
    DateTime dt = {0};

    timestamp_to_datetime(-10000, &dt);

    TEST_ASSERT_EQUAL_INT16(2000, dt.year);
    TEST_ASSERT_EQUAL_INT8(1, dt.month);
    TEST_ASSERT_EQUAL_INT8(1, dt.day);
    TEST_ASSERT_EQUAL_INT8(0, dt.hour);
    TEST_ASSERT_EQUAL_INT8(0, dt.min);
    TEST_ASSERT_EQUAL_INT8(0, dt.sec);
    TEST_ASSERT_EQUAL_INT8(6, dt.wday);
}

static void test_sync_powman_timer_skips_pre_2000_write_to_rtc(void) {
    RESET_FAKE(i2c_read_from_slave);
    i2c_read_from_slave_fake.return_val = PICO_ERROR_GENERIC; /* RTC invalid */
    i2c_write_to_slave_fake.return_val = 7;

    /* Pre-2000 POWMAN time must NOT overwrite RX8025 */
    mock_pico_set_powman_ms(5000ULL);
    sync_powman_timer_callback(0, NULL);
    TEST_ASSERT_EQUAL_UINT(0, i2c_write_to_slave_fake.call_count);

    /* Post-2000 POWMAN time (>= TIMESTAMP_2000_01_01) SHOULD write RX8025 */
    mock_pico_set_powman_ms(((uint64_t)TIMESTAMP_2000_01_01 + 123ULL) * 1000ULL);
    sync_powman_timer_callback(0, NULL);
    TEST_ASSERT_EQUAL_UINT(1, i2c_write_to_slave_fake.call_count);
}

static void test_on_alarm_conf_changed_tracks_alarm_seconds(void) {
    /* Flush any prior pending state */
    fake_alarm_day = 0;
    RESET_FAKE(i2c_read_from_slave);
    RESET_FAKE(i2c_write_to_slave);
    set_virtual_register_fake.return_val = 1;
    i2c_read_from_slave_fake.return_val = 1;
    i2c_write_to_slave_fake.return_val = 1;
    TEST_ASSERT_TRUE(rtc_flush_pending_alarm_conf());
    TEST_ASSERT_FALSE(rtc_has_pending_alarm_conf());

    current_rpi_state = STATE_OFF;
    on_alarm_conf_changed(CONF_ALARM1_SECOND, 0x00, 0x30);
    TEST_ASSERT_TRUE(rtc_has_pending_alarm_conf());

    TEST_ASSERT_TRUE(rtc_flush_pending_alarm_conf());
    TEST_ASSERT_FALSE(rtc_has_pending_alarm_conf());

    current_rpi_state = STATE_ON;
    on_alarm_conf_changed(CONF_ALARM2_SECOND, 0x00, 0x45);
    TEST_ASSERT_TRUE(rtc_has_pending_alarm_conf());
}

static void test_powman_sync_coalesces_sequential_writes_to_one_sync(void) {
    /* Clear any pending flag from prior tests */
    RESET_FAKE(i2c_read_from_slave);
    i2c_read_from_slave_fake.custom_fake = fake_rtc_i2c_read;
    rtc_flush_pending_powman_sync();
    RESET_FAKE(i2c_read_from_slave);
    i2c_read_from_slave_fake.custom_fake = fake_rtc_i2c_read;

    mock_pico_set_time_us(1000000ULL);
    for (int i = 0; i < 7; i++) {
        rtc_schedule_powman_sync();
        mock_pico_advance_time_us(10000ULL); /* 10 ms between register writes */
        rtc_process_pending_powman_sync();
        TEST_ASSERT_EQUAL_UINT(0, i2c_read_from_slave_fake.call_count);
        TEST_ASSERT_TRUE(rtc_has_pending_powman_sync());
    }

    /* 89 ms after the 7th write: still pending */
    mock_pico_advance_time_us(79000ULL);
    rtc_process_pending_powman_sync();
    TEST_ASSERT_EQUAL_UINT(0, i2c_read_from_slave_fake.call_count);
    TEST_ASSERT_TRUE(rtc_has_pending_powman_sync());

    /* 100 ms after the 7th write: rtc_sync_powman_timer() runs once and arms its 100 ms callback */
    mock_pico_advance_time_us(11000ULL);
    rtc_process_pending_powman_sync();
    TEST_ASSERT_FALSE(rtc_has_pending_powman_sync());
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());

    /* After the internal 100 ms alarm fires, RTC is read exactly once */
    mock_pico_advance_time_us(100000ULL);
    TEST_ASSERT_EQUAL_UINT(1, i2c_read_from_slave_fake.call_count);

    /* Subsequent poll does not re-sync */
    mock_pico_advance_time_us(500000ULL);
    rtc_process_pending_powman_sync();
    TEST_ASSERT_EQUAL_UINT(1, i2c_read_from_slave_fake.call_count);
}

static void test_rtc_handles_i2c_timeout_errors_safely(void) {
    RESET_FAKE(i2c_read_from_slave);
    RESET_FAKE(i2c_write_to_slave);
    i2c_read_from_slave_fake.return_val = PICO_ERROR_TIMEOUT;
    i2c_write_to_slave_fake.return_val = PICO_ERROR_TIMEOUT;

    DateTime dt = {.year = 2026, .month = 6, .day = 15, .hour = 12, .min = 0, .sec = 0, .wday = 1};
    TEST_ASSERT_FALSE(rtc_get_time(&dt));
    TEST_ASSERT_FALSE(rtc_set_time(&dt));
}

static void test_powman_sync_deferred_during_file_transfer_and_runs_after(void) {
    /* Clear any pending flag from prior tests */
    RESET_FAKE(i2c_read_from_slave);
    i2c_read_from_slave_fake.custom_fake = fake_rtc_i2c_read;
    i2c_is_file_transfer_active_fake.return_val = false;
    rtc_flush_pending_powman_sync();
    RESET_FAKE(i2c_read_from_slave);
    i2c_read_from_slave_fake.custom_fake = fake_rtc_i2c_read;

    mock_pico_set_time_us(2000000ULL);
    rtc_schedule_powman_sync();

    /* Advance past the 100 ms debounce while a file transfer is active */
    i2c_is_file_transfer_active_fake.return_val = true;
    mock_pico_advance_time_us(150000ULL);
    rtc_process_pending_powman_sync();
    TEST_ASSERT_TRUE(rtc_has_pending_powman_sync());
    TEST_ASSERT_EQUAL_UINT(0, mock_pico_active_alarm_count());
    TEST_ASSERT_EQUAL_UINT(0, i2c_read_from_slave_fake.call_count);

    /* Transfer finishes -> next poll schedules and executes the sync once */
    i2c_is_file_transfer_active_fake.return_val = false;
    rtc_process_pending_powman_sync();
    TEST_ASSERT_FALSE(rtc_has_pending_powman_sync());
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());

    mock_pico_advance_time_us(100000ULL);
    TEST_ASSERT_EQUAL_UINT(1, i2c_read_from_slave_fake.call_count);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_can_cur_time_turn_off_rpi_returns_false_when_alarm_unconfigured);
    RUN_TEST(test_can_cur_time_turn_off_rpi_returns_false_when_scheduled_time_invalid);
    RUN_TEST(test_can_cur_time_turn_off_rpi_uses_standard_timeline_with_dst);
    RUN_TEST(test_can_cur_time_turn_off_rpi_returns_false_when_state_on);
    RUN_TEST(test_rtc_get_time_rejects_i2c_error_short_read_and_bad_bcd);
    RUN_TEST(test_rtc_set_time_requires_7_bytes_written_and_valid_year);
    RUN_TEST(test_timestamp_to_datetime_clamps_negative_to_2000_01_01);
    RUN_TEST(test_sync_powman_timer_skips_pre_2000_write_to_rtc);
    RUN_TEST(test_on_alarm_conf_changed_tracks_alarm_seconds);
    RUN_TEST(test_powman_sync_coalesces_sequential_writes_to_one_sync);
    RUN_TEST(test_rtc_handles_i2c_timeout_errors_safely);
    RUN_TEST(test_powman_sync_deferred_during_file_transfer_and_runs_after);
    return UNITY_END();
}
