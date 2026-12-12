#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "script.h"
#include "rtc.h"
#include "dst.h"
#include "dst_time.h"
#include "conf.h"
#include "fatfs_disk.h"
#include "main.h"
#include "log.h"
#include "ff.h"

DEFINE_FFF_GLOBALS;

extern bool str_to_datetime(const char *str, DateTime *dt);

uint8_t current_rpi_state = STATE_OFF;

FAKE_VALUE_FUNC(FRESULT, f_open, FIL *, const char *, BYTE);
FAKE_VALUE_FUNC(FRESULT, f_close, FIL *);
FAKE_VALUE_FUNC(FRESULT, f_read, FIL *, void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_write, FIL *, const void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_stat, const char *, FILINFO *);
FAKE_VALUE_FUNC(char *, f_read_line, char *, int, FIL *);

FAKE_VALUE_FUNC(bool, file_exists, const char *);
FAKE_VALUE_FUNC(bool, file_delete, const char *);

FAKE_VALUE_FUNC(bool, conf_set, const char *, uint8_t);
FAKE_VALUE_FUNC(int64_t, rtc_get_timestamp, bool *);
FAKE_VOID_FUNC(log_current_rpi_state);

FAKE_VALUE_FUNC(bool, dst_get_rule, DstRule *);
FAKE_VALUE_FUNC(bool, dst_get_standard_now, int64_t *);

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

int64_t get_total_seconds(DateTime *dt) {
    return dst_calendar_seconds(dt->year, dt->month, dt->day, dt->hour, dt->min, dt->sec);
}

void timestamp_to_datetime(int64_t timestamp, DateTime *dt) {
    if (timestamp < 0) {
        timestamp = 0;
    }
    int64_t days = timestamp / 86400;
    int64_t rem = timestamp % 86400;
    int year = 2000;
    while (true) {
        int dy = is_leap(year) ? 366 : 365;
        if (days < dy) {
            break;
        }
        days -= dy;
        year++;
    }
    int month = 1;
    while (month <= 12) {
        int dm = get_days_in_month(year, month);
        if (days < dm) {
            break;
        }
        days -= dm;
        month++;
    }
    dt->year = (int16_t)year;
    dt->month = (int8_t)month;
    dt->day = (int8_t)(days + 1);
    dt->hour = (int8_t)(rem / 3600);
    dt->min = (int8_t)((rem % 3600) / 60);
    dt->sec = (int8_t)(rem % 60);
    dt->wday = 0;
}

static bool fake_dst_get_rule_disabled(DstRule *r) {
    memset(r, 0, sizeof(*r));
    return true;
}

static const char *fake_wpi_data = NULL;
static size_t fake_wpi_len = 0;
static char fake_act_out[4096];
static size_t fake_act_out_len = 0;
static char fake_skd_lines[8][128];
static size_t fake_skd_line_count = 0;
static size_t fake_skd_line_pos = 0;
static int64_t fake_std_now = 0;
static uint8_t fake_conf_alarm1_day = 0x99;
static uint8_t fake_conf_alarm2_day = 0x99;

static int64_t fake_rtc_ts_valid(bool *valid) {
    if (valid) {
        *valid = true;
    }
    return fake_std_now;
}

static bool fake_dst_now(int64_t *ts) {
    *ts = fake_std_now;
    return true;
}

static char *fake_f_read_line_skd(char *buf, int len, FIL *fp) {
    (void)fp;
    if (fake_skd_line_pos >= fake_skd_line_count) {
        return NULL;
    }
    snprintf(buf, (size_t)len, "%s", fake_skd_lines[fake_skd_line_pos++]);
    return buf;
}

static bool fake_conf_set_record(const char *key, uint8_t val) {
    if (strcmp(key, CONF_ALARM1_DAY) == 0) {
        fake_conf_alarm1_day = val;
    } else if (strcmp(key, CONF_ALARM2_DAY) == 0) {
        fake_conf_alarm2_day = val;
    }
    return true;
}

static bool fake_file_exists_skd(const char *path) {
    return strcmp(path, SKD_SCRIPT_PATH) == 0;
}

static FRESULT fake_f_stat_wpi(const char *path, FILINFO *info) {
    (void)path;
    memset(info, 0, sizeof(*info));
    info->fsize = (uint32_t)fake_wpi_len;
    return FR_OK;
}

static FRESULT fake_f_read_wpi(FIL *fp, void *dst, UINT len, UINT *read_bytes) {
    (void)fp;
    UINT n = (len > fake_wpi_len) ? (UINT)fake_wpi_len : len;
    if (fake_wpi_data && n > 0) {
        memcpy(dst, fake_wpi_data, n);
    }
    if (read_bytes) {
        *read_bytes = n;
    }
    return FR_OK;
}

static FRESULT fake_f_write_capture(FIL *fp, const void *src, UINT len, UINT *written) {
    (void)fp;
    if (fake_act_out_len + len < sizeof(fake_act_out)) {
        memcpy(&fake_act_out[fake_act_out_len], src, len);
        fake_act_out_len += len;
        fake_act_out[fake_act_out_len] = '\0';
    }
    if (written) {
        *written = len;
    }
    return FR_OK;
}

void setUp(void) {
    mock_pico_reset();
    current_rpi_state = STATE_OFF;
    fake_wpi_data = NULL;
    fake_wpi_len = 0;
    fake_act_out_len = 0;
    fake_act_out[0] = '\0';
    fake_skd_line_count = 0;
    fake_skd_line_pos = 0;
    fake_std_now = 0;
    fake_conf_alarm1_day = 0x99;
    fake_conf_alarm2_day = 0x99;

    RESET_FAKE(f_open);
    RESET_FAKE(f_close);
    RESET_FAKE(f_read);
    RESET_FAKE(f_write);
    RESET_FAKE(f_stat);
    RESET_FAKE(f_read_line);
    RESET_FAKE(file_exists);
    RESET_FAKE(file_delete);
    RESET_FAKE(conf_set);
    RESET_FAKE(rtc_get_timestamp);
    RESET_FAKE(log_current_rpi_state);
    RESET_FAKE(dst_get_rule);
    RESET_FAKE(dst_get_standard_now);
    FFF_RESET_HISTORY();

    f_open_fake.return_val = FR_OK;
    f_close_fake.return_val = FR_OK;
    dst_get_rule_fake.custom_fake = fake_dst_get_rule_disabled;
}

void tearDown(void) {
}

static void test_str_to_datetime_validates_calendar_ranges(void) {
    DateTime dt = {0};

    TEST_ASSERT_FALSE(str_to_datetime("1999-01-01 00:00:00", &dt));
    TEST_ASSERT_FALSE(str_to_datetime("2025-00-01 00:00:00", &dt));
    TEST_ASSERT_FALSE(str_to_datetime("2025-13-01 00:00:00", &dt));
    TEST_ASSERT_FALSE(str_to_datetime("2025-01-00 00:00:00", &dt));
    TEST_ASSERT_FALSE(str_to_datetime("2025-01-32 00:00:00", &dt));
    TEST_ASSERT_FALSE(str_to_datetime("2025-02-29 00:00:00", &dt)); /* non-leap year */
    TEST_ASSERT_FALSE(str_to_datetime("2025-06-15 24:00:00", &dt));
    TEST_ASSERT_FALSE(str_to_datetime("2025-06-15 12:60:00", &dt));
    TEST_ASSERT_FALSE(str_to_datetime("2025-06-15 12:00:60", &dt));

    TEST_ASSERT_TRUE(str_to_datetime("2024-02-29 23:59:59", &dt)); /* leap year */
    TEST_ASSERT_EQUAL_INT16(2024, dt.year);
    TEST_ASSERT_EQUAL_INT8(2, dt.month);
    TEST_ASSERT_EQUAL_INT8(29, dt.day);
}

static void test_parse_wpi_script_rejects_zero_period_and_inverted_bounds(void) {
    Action actions[16];
    int num_actions = -1;

    const char *zero_period =
        "BEGIN 2026-01-01 00:00:00\n"
        "END   2026-01-02 00:00:00\n"
        "ON    S0\n"
        "OFF   S0\n";
    TEST_ASSERT_FALSE(parse_wpi_script(zero_period, actions, &num_actions,
                                       dst_calendar_seconds(2026, 1, 1, 12, 0, 0)));

    const char *inverted =
        "BEGIN 2026-01-02 00:00:00\n"
        "END   2026-01-01 00:00:00\n"
        "ON    M5\n"
        "OFF   M5\n";
    TEST_ASSERT_FALSE(parse_wpi_script(inverted, actions, &num_actions,
                                       dst_calendar_seconds(2026, 1, 1, 0, 0, 0)));
}

static void test_parse_wpi_script_skips_10_years_of_1s_cycles_in_o1_time(void) {
    Action *actions = malloc(sizeof(Action) * 4096);
    TEST_ASSERT_NOT_NULL(actions);
    int num_actions = 0;

    const char *script =
        "BEGIN 2016-01-01 00:00:00\n"
        "END   2026-01-01 00:00:10\n"
        "ON    S1\n"
        "OFF   S1\n";
    int64_t cur = dst_calendar_seconds(2026, 1, 1, 0, 0, 1);

    TEST_ASSERT_TRUE(parse_wpi_script(script, actions, &num_actions, cur));
    TEST_ASSERT_TRUE(num_actions >= 2);
    /* Shifted cycle begins at 2026-01-01 00:00:00 (2s period divides 10y evenly) */
    TEST_ASSERT_TRUE(actions[0].is_up);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)dst_calendar_seconds(2026, 1, 1, 0, 0, 0), actions[0].time);
    free(actions);
}

static void test_convert_wpi_to_act_heap_allocates_actions_without_leaks(void) {
    const char *script =
        "BEGIN 2026-06-01 00:00:00\n"
        "END   2026-06-01 00:30:00\n"
        "ON    M10\n"
        "OFF   M20\n";
    fake_wpi_data = script;
    fake_wpi_len = strlen(script);
    f_stat_fake.custom_fake = fake_f_stat_wpi;
    f_read_fake.custom_fake = fake_f_read_wpi;
    f_write_fake.custom_fake = fake_f_write_capture;

    TEST_ASSERT_TRUE(convert_wpi_to_act("/schedule/schedule.wpi", "/schedule/schedule.act",
                                        dst_calendar_seconds(2026, 6, 1, 0, 0, 0)));
    TEST_ASSERT_NOT_NULL(strstr(fake_act_out, "UP 2026-06-01 00:00:00\n"));
    TEST_ASSERT_NOT_NULL(strstr(fake_act_out, "DN 2026-06-01 00:10:00\n"));
}

static void setup_skd_test_environment(int64_t now_ts, const char *line0) {
    fake_std_now = now_ts;
    fake_skd_line_count = 1;
    fake_skd_line_pos = 0;
    snprintf(fake_skd_lines[0], sizeof(fake_skd_lines[0]), "%s", line0);

    file_exists_fake.custom_fake = fake_file_exists_skd;
    rtc_get_timestamp_fake.custom_fake = fake_rtc_ts_valid;
    dst_get_standard_now_fake.custom_fake = fake_dst_now;
    f_read_line_fake.custom_fake = fake_f_read_line_skd;
    conf_set_fake.custom_fake = fake_conf_set_record;
}

static void test_load_script_schedules_single_remaining_shutdown_action(void) {
    int64_t now_ts = dst_calendar_seconds(2026, 6, 15, 10, 0, 0);
    int64_t dn_ts = dst_calendar_seconds(2026, 6, 15, 12, 0, 0);
    char line[64];
    snprintf(line, sizeof(line), "D%lld\n", (long long)dn_ts);

    current_rpi_state = STATE_ON;
    setup_skd_test_environment(now_ts, line);

    TEST_ASSERT_TRUE(load_script(true));
    TEST_ASSERT_TRUE(is_script_in_use());
    TEST_ASSERT_EQUAL_HEX8(0x15, fake_conf_alarm2_day);
    TEST_ASSERT_EQUAL_HEX8(0x00, fake_conf_alarm1_day);
}

static void test_load_script_schedules_single_remaining_startup_action(void) {
    int64_t now_ts = dst_calendar_seconds(2026, 6, 15, 10, 0, 0);
    int64_t up_ts = dst_calendar_seconds(2026, 6, 16, 8, 0, 0);
    char line[64];
    snprintf(line, sizeof(line), "U%lld\n", (long long)up_ts);

    current_rpi_state = STATE_OFF;
    setup_skd_test_environment(now_ts, line);

    TEST_ASSERT_TRUE(load_script(true));
    TEST_ASSERT_TRUE(is_script_in_use());
    TEST_ASSERT_EQUAL_HEX8(0x16, fake_conf_alarm1_day);
    TEST_ASSERT_EQUAL_HEX8(0x00, fake_conf_alarm2_day);
}

static void test_load_script_returns_false_when_no_future_actions_remain(void) {
    int64_t now_ts = dst_calendar_seconds(2026, 6, 15, 10, 0, 0);
    int64_t past_ts = dst_calendar_seconds(2026, 6, 15, 9, 0, 0);
    char line[64];
    snprintf(line, sizeof(line), "D%lld\n", (long long)past_ts);

    current_rpi_state = STATE_ON;
    setup_skd_test_environment(now_ts, line);

    TEST_ASSERT_FALSE(load_script(true));
    TEST_ASSERT_FALSE(is_script_in_use());
}

static void test_convert_act_to_skd_closes_both_files_on_header_write_error(void) {
    f_write_fake.return_val = FR_INT_ERR;

    TEST_ASSERT_FALSE(convert_act_to_skd("/schedule/schedule.act", "/schedule/schedule.skd"));
    TEST_ASSERT_EQUAL_UINT(2, f_close_fake.call_count);
}

static void test_convert_act_to_skd_handles_long_inline_comment(void) {
    fake_skd_line_count = 1;
    fake_skd_line_pos = 0;
    snprintf(fake_skd_lines[0], sizeof(fake_skd_lines[0]),
             "UP 2026-06-15 10:00:00 # a long inline comment exceeding thirty-two chars!\n");

    f_read_line_fake.custom_fake = fake_f_read_line_skd;
    f_write_fake.custom_fake = fake_f_write_capture;

    TEST_ASSERT_TRUE(convert_act_to_skd("/schedule/schedule.act", "/schedule/schedule.skd"));
    TEST_ASSERT_EQUAL_UINT(2, f_close_fake.call_count);
    TEST_ASSERT_NOT_NULL(strstr(fake_act_out, "# a long inline comment exceeding thirty-two chars!"));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_str_to_datetime_validates_calendar_ranges);
    RUN_TEST(test_parse_wpi_script_rejects_zero_period_and_inverted_bounds);
    RUN_TEST(test_parse_wpi_script_skips_10_years_of_1s_cycles_in_o1_time);
    RUN_TEST(test_convert_wpi_to_act_heap_allocates_actions_without_leaks);
    RUN_TEST(test_load_script_schedules_single_remaining_shutdown_action);
    RUN_TEST(test_load_script_schedules_single_remaining_startup_action);
    RUN_TEST(test_load_script_returns_false_when_no_future_actions_remain);
    RUN_TEST(test_convert_act_to_skd_closes_both_files_on_header_write_error);
    RUN_TEST(test_convert_act_to_skd_handles_long_inline_comment);
    return UNITY_END();
}
