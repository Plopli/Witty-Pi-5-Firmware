#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "dst.h"
#include "dst_time.h"
#include "conf.h"
#include "rtc.h"
#include "main.h"
#include "log.h"

DEFINE_FFF_GLOBALS;

uint8_t current_rpi_state = STATE_OFF;

FAKE_VALUE_FUNC(uint8_t, conf_get, const char *);
FAKE_VALUE_FUNC(bool, conf_set, const char *, uint8_t);
FAKE_VOID_FUNC(conf_sync);
FAKE_VALUE_FUNC(bool, register_item_changed_callback, const char *, item_changed_callback_t);
FAKE_VALUE_FUNC(int64_t, rtc_get_timestamp, bool *);
FAKE_VALUE_FUNC(bool, rtc_set_timestamp, int64_t);

void debug_log(const char *fmt, ...) {
    (void)fmt;
}

static bool is_leap(int year) {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int get_days_in_month(int year, int month) {
    static const int days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) {
        return 0;
    }
    if (month == 2 && is_leap(year)) {
        return 29;
    }
    return days[month - 1];
}

void timestamp_to_datetime(int64_t timestamp, DateTime *dt) {
    if (timestamp < 0) {
        timestamp = 0;
    }
    int year = dst_year_from_seconds(timestamp);
    int month = 1;
    while (month < 12 && timestamp >= dst_calendar_seconds(year, month + 1, 1, 0, 0, 0)) {
        month++;
    }
    int64_t rem = timestamp - dst_calendar_seconds(year, month, 1, 0, 0, 0);
    memset(dt, 0, sizeof(*dt));
    dt->year = (int16_t)year;
    dt->month = (int8_t)month;
    dt->day = (int8_t)(1 + rem / 86400);
    rem %= 86400;
    dt->hour = (int8_t)(rem / 3600);
    rem %= 3600;
    dt->min = (int8_t)(rem / 60);
    dt->sec = (int8_t)(rem % 60);
}

static int64_t fake_rtc_ts = 0;
static uint8_t fake_alarm1_day = 0;
static uint8_t fake_alarm1_hour = 0;
static uint8_t fake_alarm1_min = 0;
static uint8_t fake_alarm1_sec = 0;

static uint8_t fake_conf_get(const char *key) {
    if (strcmp(key, CONF_ALARM1_DAY) == 0) return fake_alarm1_day;
    if (strcmp(key, CONF_ALARM1_HOUR) == 0) return fake_alarm1_hour;
    if (strcmp(key, CONF_ALARM1_MINUTE) == 0) return fake_alarm1_min;
    if (strcmp(key, CONF_ALARM1_SECOND) == 0) return fake_alarm1_sec;
    return 0;
}

static int64_t fake_rtc_get_ts(bool *valid) {
    if (valid) *valid = true;
    return fake_rtc_ts;
}

void setUp(void) {
    mock_pico_reset();
    current_rpi_state = STATE_OFF;
    fake_rtc_ts = 0;
    fake_alarm1_day = 0;
    fake_alarm1_hour = 0;
    fake_alarm1_min = 0;
    fake_alarm1_sec = 0;

    RESET_FAKE(conf_get);
    RESET_FAKE(conf_set);
    RESET_FAKE(conf_sync);
    RESET_FAKE(register_item_changed_callback);
    RESET_FAKE(rtc_get_timestamp);
    RESET_FAKE(rtc_set_timestamp);
    FFF_RESET_HISTORY();

    conf_get_fake.custom_fake = fake_conf_get;
    rtc_get_timestamp_fake.custom_fake = fake_rtc_get_ts;
}

void tearDown(void) {
}

static void test_dst_configured_alarm_ready_overdue_across_jan_feb_boundary(void) {
    fake_alarm1_day = 0x31;
    fake_alarm1_hour = 0x23;
    fake_alarm1_min = 0x59;
    fake_alarm1_sec = 0x59;

    /* RTC is 3s past Jan 31 23:59:59 -> Feb 1 00:00:02 (Feb has no day 31!) */
    fake_rtc_ts = dst_calendar_seconds(2026, 2, 1, 0, 0, 2);

    TEST_ASSERT_FALSE(dst_configured_alarm_ready(false));
    TEST_ASSERT_TRUE(dst_configured_alarm_ready(true));
}

static void test_dst_configured_alarm_ready_overdue_across_year_boundary(void) {
    fake_alarm1_day = 0x31;
    fake_alarm1_hour = 0x23;
    fake_alarm1_min = 0x59;
    fake_alarm1_sec = 0x58;

    /* RTC is 3s past Dec 31 23:59:58 -> Jan 1 00:00:01 */
    fake_rtc_ts = dst_calendar_seconds(2027, 1, 1, 0, 0, 1);

    TEST_ASSERT_FALSE(dst_configured_alarm_ready(false));
    TEST_ASSERT_TRUE(dst_configured_alarm_ready(true));
}

static void test_dst_configured_alarm_ready_rejects_stale_alarm_after_grace_window(void) {
    fake_alarm1_day = 0x31;
    fake_alarm1_hour = 0x23;
    fake_alarm1_min = 0x59;
    fake_alarm1_sec = 0x59;

    fake_rtc_ts = dst_calendar_seconds(2026, 2, 1, 0, 5, 0);

    TEST_ASSERT_FALSE(dst_configured_alarm_ready(false));
    TEST_ASSERT_FALSE(dst_configured_alarm_ready(true));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_dst_configured_alarm_ready_overdue_across_jan_feb_boundary);
    RUN_TEST(test_dst_configured_alarm_ready_overdue_across_year_boundary);
    RUN_TEST(test_dst_configured_alarm_ready_rejects_stale_alarm_after_grace_window);
    return UNITY_END();
}
