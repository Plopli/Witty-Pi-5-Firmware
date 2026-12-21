#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "log.h"
#include "conf.h"
#include "rtc.h"
#include "i2c.h"
#include "file_admin.h"
#include "usb_msc_device.h"
#include "ff.h"

DEFINE_FFF_GLOBALS;

extern bool log_write(const char *data, size_t len);

FATFS filesystem;

static char captured_file_log[16384];
static size_t captured_file_log_len = 0;

FAKE_VOID_FUNC(timestamp_to_datetime, int64_t, DateTime *);
FAKE_VALUE_FUNC(uint8_t, conf_get, const char *);
FAKE_VALUE_FUNC(bool, conf_set, const char *, uint8_t);
FAKE_VALUE_FUNC(bool, i2c_external_slave_pause);
FAKE_VOID_FUNC(i2c_external_slave_resume);
FAKE_VALUE_FUNC(bool, i2c_external_slave_is_quiet, uint32_t);
FAKE_VALUE_FUNC(bool, i2c_download_stream_has_pending_data);
FAKE_VALUE_FUNC(bool, i2c_is_upload_active);
FAKE_VALUE_FUNC(bool, ota_is_active);
FAKE_VALUE_FUNC(bool, file_admin_download_is_active);
FAKE_VALUE_FUNC(bool, is_usb_msc_device_mounted);
FAKE_VOID_FUNC(usb_msc_ensure_ejected);

FAKE_VALUE_FUNC(FRESULT, f_open, FIL *, const char *, BYTE);
FAKE_VALUE_FUNC(FRESULT, f_write, FIL *, const void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_sync, FIL *);
FAKE_VALUE_FUNC(FRESULT, f_close, FIL *);
FAKE_VALUE_FUNC(FRESULT, f_stat, const char *, FILINFO *);
FAKE_VALUE_FUNC(FRESULT, f_unlink, const char *);
FAKE_VALUE_FUNC(FRESULT, f_rename, const char *, const char *);

static uint32_t fake_log_file_size = 0;
static FRESULT fake_log_stat_res = FR_NO_FILE;

static FRESULT fake_f_stat_log(const char *path, FILINFO *info) {
    (void)path;
    if (fake_log_stat_res == FR_OK && info != NULL) {
        memset(info, 0, sizeof(*info));
        info->fsize = fake_log_file_size;
    }
    return fake_log_stat_res;
}

static void fake_timestamp_to_datetime(int64_t timestamp, DateTime *dt) {
    int64_t sec = timestamp;
    if (sec < 0) {
        sec = 0;
    }
    int64_t days = sec / 86400;
    int64_t rem = sec % 86400;
    dt->year = 2000;
    dt->month = 1;
    dt->day = (int8_t)(1 + days);
    dt->hour = (int8_t)(rem / 3600);
    dt->min = (int8_t)((rem % 3600) / 60);
    dt->sec = (int8_t)(rem % 60);
    dt->wday = 6;
}

static FRESULT capture_f_write(FIL *fp, const void *src, UINT len, UINT *written) {
    (void)fp;
    UINT to_copy = len;
    if (captured_file_log_len + to_copy < sizeof(captured_file_log)) {
        memcpy(&captured_file_log[captured_file_log_len], src, to_copy);
        captured_file_log_len += to_copy;
        captured_file_log[captured_file_log_len] = '\0';
    }
    if (written) {
        *written = len;
    }
    return FR_OK;
}

static void drain_ring_buffer(void) {
    conf_get_fake.return_val = 1;
    captured_file_log_len = 0;
    captured_file_log[0] = '\0';
    save_logs_to_file();
    process_log_task();
    captured_file_log_len = 0;
    captured_file_log[0] = '\0';
}

void setUp(void) {
    mock_pico_reset();

    RESET_FAKE(timestamp_to_datetime);
    RESET_FAKE(conf_get);
    RESET_FAKE(conf_set);
    RESET_FAKE(i2c_external_slave_pause);
    RESET_FAKE(i2c_external_slave_resume);
    RESET_FAKE(i2c_external_slave_is_quiet);
    RESET_FAKE(i2c_download_stream_has_pending_data);
    RESET_FAKE(i2c_is_upload_active);
    RESET_FAKE(ota_is_active);
    RESET_FAKE(file_admin_download_is_active);
    RESET_FAKE(is_usb_msc_device_mounted);
    RESET_FAKE(usb_msc_ensure_ejected);
    RESET_FAKE(f_open);
    RESET_FAKE(f_write);
    RESET_FAKE(f_sync);
    RESET_FAKE(f_close);
    RESET_FAKE(f_stat);
    RESET_FAKE(f_unlink);
    RESET_FAKE(f_rename);
    FFF_RESET_HISTORY();

    fake_log_file_size = 0;
    fake_log_stat_res = FR_NO_FILE;
    timestamp_to_datetime_fake.custom_fake = fake_timestamp_to_datetime;
    f_write_fake.custom_fake = capture_f_write;
    f_open_fake.return_val = FR_OK;
    f_sync_fake.return_val = FR_OK;
    f_close_fake.return_val = FR_OK;
    f_stat_fake.custom_fake = fake_f_stat_log;
    f_unlink_fake.return_val = FR_OK;
    f_rename_fake.return_val = FR_OK;
    i2c_is_upload_active_fake.return_val = false;

    mock_pico_set_time_us(6000000);
    drain_ring_buffer();
    RESET_FAKE(timestamp_to_datetime);
    timestamp_to_datetime_fake.custom_fake = fake_timestamp_to_datetime;
}

void tearDown(void) {
}

static void test_debug_log_unsynced_pre_2000_timestamp_clamps_safely(void) {
    mock_pico_set_powman_ms(1500);
    conf_get_fake.return_val = 1;

    debug_log("boot\n");

    TEST_ASSERT_EQUAL_UINT(1, timestamp_to_datetime_fake.call_count);
    TEST_ASSERT_EQUAL_INT64(0, timestamp_to_datetime_fake.arg0_val);

    save_logs_to_file();
    TEST_ASSERT_EQUAL_STRING("[01-01 00:00:00.500] boot\n", captured_file_log);
}

static void test_debug_log_negative_timestamp_clamps_to_zero(void) {
    /* Force powman timer read to 0 and check ms formatting */
    mock_pico_set_powman_ms(0);
    conf_get_fake.return_val = 1;

    debug_log("zero\n");

    TEST_ASSERT_EQUAL_INT64(0, timestamp_to_datetime_fake.arg0_val);
    save_logs_to_file();
    TEST_ASSERT_EQUAL_STRING("[01-01 00:00:00.000] zero\n", captured_file_log);
}

static void test_debug_log_overlong_message_truncates_without_overread(void) {
    char long_msg[401];
    memset(long_msg, 'A', 400);
    long_msg[400] = '\0';

    mock_pico_set_powman_ms((uint64_t)TIMESTAMP_2000_01_01 * 1000ULL + 500ULL);
    conf_get_fake.return_val = 1;

    debug_log("%s", long_msg);

    save_logs_to_file();
    /* MAX_MESSAGE_SIZE (256) total bytes: 21-char timestamp header + 235 'A' chars */
    TEST_ASSERT_EQUAL_UINT(256, captured_file_log_len);
    TEST_ASSERT_EQUAL_INT(0, memcmp(captured_file_log, "[01-01 00:00:00.500] ", 21));
    for (size_t i = 21; i < 256; i++) {
        TEST_ASSERT_EQUAL_CHAR('A', captured_file_log[i]);
    }
}

static void test_debug_log_post_2000_timestamp_formats_accurately(void) {
    mock_pico_set_powman_ms(((uint64_t)TIMESTAMP_2000_01_01 + 3661ULL) * 1000ULL + 250ULL);
    conf_get_fake.return_val = 1;

    debug_log("ok %d\n", 42);

    TEST_ASSERT_EQUAL_INT64(3661, timestamp_to_datetime_fake.arg0_val);
    save_logs_to_file();
    TEST_ASSERT_EQUAL_STRING("[01-01 01:01:01.250] ok 42\n", captured_file_log);
}

static void test_log_write_uses_irq_lock_and_restores(void) {
    uint32_t before = mock_pico_get_irq_disable_count();

    TEST_ASSERT_FALSE(mock_pico_are_irqs_disabled());
    TEST_ASSERT_TRUE(log_write("abc", 3));
    TEST_ASSERT_EQUAL_UINT32(before + 1, mock_pico_get_irq_disable_count());
    TEST_ASSERT_FALSE(mock_pico_are_irqs_disabled());
}

static void test_log_write_rejects_full_and_oversized_without_wraparound(void) {
    /* Cannot hold > 8192 bytes */
    char big[8193];
    memset(big, 'X', sizeof(big));
    TEST_ASSERT_FALSE(log_write(big, sizeof(big)));

    /* Fill 8000 bytes, then reject 200 more */
    char chunk[1000];
    memset(chunk, 'Y', sizeof(chunk));
    for (int i = 0; i < 8; i++) {
        TEST_ASSERT_TRUE(log_write(chunk, sizeof(chunk)));
    }
    TEST_ASSERT_FALSE(log_write(chunk, 200));

    /* Drain cleanly */
    drain_ring_buffer();
}

static void test_ring_buffer_wrap_around_preserves_data_without_oob_read(void) {
    /* Advance write_idx / read_idx near 8192-byte ring wrap boundary */
    conf_get_fake.return_val = 0; /* file logging disabled while advancing */
    char filler[500];
    memset(filler, '.', sizeof(filler));
    for (int i = 0; i < 16; i++) {
        TEST_ASSERT_TRUE(log_write(filler, sizeof(filler)));
        process_log_task();
    }

    /* Enable file logging and write 300-byte pattern straddling index 8000..8300 (wraps past 8192) */
    conf_get_fake.return_val = 1;
    char pattern[300];
    for (size_t i = 0; i < sizeof(pattern); i++) {
        pattern[i] = (char)('A' + (i % 26));
    }
    TEST_ASSERT_TRUE(log_write(pattern, sizeof(pattern)));

    /* process_log_task prints wrapped chunks with %.*s (must not read past buffer or clobber byte 0) */
    process_log_task();

    /* File save must still observe exact uncorrupted 300-byte pattern */
    captured_file_log_len = 0;
    save_logs_to_file();
    TEST_ASSERT_EQUAL_UINT(sizeof(pattern), captured_file_log_len);
    TEST_ASSERT_EQUAL_MEMORY(pattern, captured_file_log, sizeof(pattern));
}

static void test_process_log_task_defers_flush_while_upload_active(void) {
    conf_get_fake.return_val = 1;
    i2c_external_slave_is_quiet_fake.return_val = true;
    is_usb_msc_device_mounted_fake.return_val = false;
    i2c_download_stream_has_pending_data_fake.return_val = false;
    file_admin_download_is_active_fake.return_val = false;
    i2c_is_upload_active_fake.return_val = true;

    TEST_ASSERT_TRUE(log_write("deferred\n", 9));
    RESET_FAKE(f_open);
    f_open_fake.return_val = FR_OK;

    process_log_task();
    TEST_ASSERT_EQUAL_UINT(0, f_open_fake.call_count);

    i2c_is_upload_active_fake.return_val = false;
    process_log_task();
    TEST_ASSERT_EQUAL_UINT(1, f_open_fake.call_count);
    TEST_ASSERT_EQUAL_STRING("deferred\n", captured_file_log);
}

static void test_save_logs_appends_without_rotation_at_exact_max_size(void) {
    conf_get_fake.return_val = 1;
    fake_log_stat_res = FR_OK;
    fake_log_file_size = LOG_FILE_MAX_BYTES - 10u;

    TEST_ASSERT_TRUE(log_write("0123456789", 10));
    RESET_FAKE(f_open);
    RESET_FAKE(f_unlink);
    RESET_FAKE(f_rename);
    f_open_fake.return_val = FR_OK;
    f_unlink_fake.return_val = FR_OK;
    f_rename_fake.return_val = FR_OK;

    save_logs_to_file();

    TEST_ASSERT_EQUAL_UINT(0, f_unlink_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, f_rename_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, f_open_fake.call_count);
    TEST_ASSERT_EQUAL_HEX8(FA_OPEN_APPEND | FA_WRITE, f_open_fake.arg2_val);
    TEST_ASSERT_EQUAL_STRING("0123456789", captured_file_log);
}

static void test_save_logs_rotates_when_exceeding_max_size(void) {
    conf_get_fake.return_val = 1;
    fake_log_stat_res = FR_OK;
    fake_log_file_size = LOG_FILE_MAX_BYTES - 5u;

    TEST_ASSERT_TRUE(log_write("hello!", 6));
    RESET_FAKE(f_open);
    RESET_FAKE(f_unlink);
    RESET_FAKE(f_rename);
    f_open_fake.return_val = FR_OK;
    f_unlink_fake.return_val = FR_NO_FILE; /* ignored if rotated file doesn't exist yet */
    f_rename_fake.return_val = FR_OK;

    save_logs_to_file();

    TEST_ASSERT_EQUAL_UINT(1, f_unlink_fake.call_count);
    TEST_ASSERT_EQUAL_STRING(LOG_FILE_ROTATED_PATH, f_unlink_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT(1, f_rename_fake.call_count);
    TEST_ASSERT_EQUAL_STRING("/log/WittyPi5.log", f_rename_fake.arg0_val);
    TEST_ASSERT_EQUAL_STRING(LOG_FILE_ROTATED_PATH, f_rename_fake.arg1_val);
    TEST_ASSERT_EQUAL_UINT(1, f_open_fake.call_count);
    TEST_ASSERT_EQUAL_HEX8(FA_CREATE_ALWAYS | FA_WRITE, f_open_fake.arg2_val);
    TEST_ASSERT_EQUAL_STRING("hello!", captured_file_log);
}

static void test_save_logs_rotation_failure_preserves_ring_buffer_and_resumes_i2c(void) {
    conf_get_fake.return_val = 1;
    i2c_external_slave_pause_fake.return_val = true;
    fake_log_stat_res = FR_OK;
    fake_log_file_size = LOG_FILE_MAX_BYTES;

    TEST_ASSERT_TRUE(log_write("keep-me\n", 8));
    RESET_FAKE(f_open);
    RESET_FAKE(f_unlink);
    RESET_FAKE(f_rename);
    RESET_FAKE(i2c_external_slave_pause);
    RESET_FAKE(i2c_external_slave_resume);
    i2c_external_slave_pause_fake.return_val = true;
    f_open_fake.return_val = FR_OK;
    f_unlink_fake.return_val = FR_OK;
    f_rename_fake.return_val = FR_INT_ERR;

    save_logs_to_file();

    TEST_ASSERT_EQUAL_UINT(1, f_rename_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, f_open_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, i2c_external_slave_pause_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, i2c_external_slave_resume_fake.call_count);

    /* Retry once rename succeeds: buffered bytes must still be intact */
    f_rename_fake.return_val = FR_OK;
    captured_file_log_len = 0;
    captured_file_log[0] = '\0';
    save_logs_to_file();

    TEST_ASSERT_EQUAL_UINT(1, f_open_fake.call_count);
    TEST_ASSERT_EQUAL_STRING("keep-me\n", captured_file_log);
}

static void test_log_copy_ring_buffer_unwrapped_preserves_file_idx(void) {
    conf_get_fake.return_val = 1;
    const char *msg = "unwrapped-hello\n";
    size_t msg_len = strlen(msg);
    TEST_ASSERT_TRUE(log_write(msg, msg_len));

    uint8_t snap[LOG_BUFFER_SIZE];
    memset(snap, 0xCC, sizeof(snap));
    size_t copied = log_copy_ring_buffer(snap, sizeof(snap));
    TEST_ASSERT_EQUAL_UINT(msg_len, copied);
    TEST_ASSERT_EQUAL_MEMORY(msg, snap, msg_len);

    /* Must not modify file_idx: save_logs_to_file() still flushes the full message */
    captured_file_log_len = 0;
    captured_file_log[0] = '\0';
    save_logs_to_file();
    TEST_ASSERT_EQUAL_UINT(msg_len, captured_file_log_len);
    TEST_ASSERT_EQUAL_MEMORY(msg, captured_file_log, msg_len);

    /* Zero/NULL guards */
    TEST_ASSERT_EQUAL_UINT(0, log_copy_ring_buffer(NULL, 16));
    TEST_ASSERT_EQUAL_UINT(0, log_copy_ring_buffer(snap, 0));
}

static void test_log_copy_ring_buffer_wrapped_is_chronological(void) {
    conf_get_fake.return_val = 0;
    char filler[1024];
    for (size_t i = 0; i < sizeof(filler); i++) {
        filler[i] = (char)('a' + (i % 26));
    }
    /* Write 9000 bytes (wraps past 8192) */
    for (int i = 0; i < 8; i++) {
        TEST_ASSERT_TRUE(log_write(filler, sizeof(filler)));
        process_log_task();
    }
    const char *tail_msg = "WRAP-END-MARKER!";
    size_t tail_len = strlen(tail_msg);
    char pad[808];
    memset(pad, 'Z', sizeof(pad));
    TEST_ASSERT_TRUE(log_write(pad, sizeof(pad)));
    process_log_task();
    TEST_ASSERT_TRUE(log_write(tail_msg, tail_len));

    uint8_t snap[LOG_BUFFER_SIZE];
    size_t copied = log_copy_ring_buffer(snap, sizeof(snap));
    TEST_ASSERT_EQUAL_UINT(LOG_BUFFER_SIZE, copied);
    /* End of chronological snapshot must be exact tail_msg preceded by 'Z's */
    TEST_ASSERT_EQUAL_MEMORY(tail_msg, snap + copied - tail_len, tail_len);
    TEST_ASSERT_EQUAL_CHAR('Z', snap[copied - tail_len - 1]);
    TEST_ASSERT_EQUAL_CHAR('Z', snap[copied - tail_len - sizeof(pad)]);

    /* Partial max_len returns the newest max_len bytes */
    uint8_t small[16];
    TEST_ASSERT_EQUAL_UINT(16, log_copy_ring_buffer(small, sizeof(small)));
    TEST_ASSERT_EQUAL_MEMORY(tail_msg, small, 16);

    /* file_idx was untouched by snapshot: tail_msg (16) + "post" (4) = 20 bytes flushed */
    conf_get_fake.return_val = 1;
    TEST_ASSERT_TRUE(log_write("post", 4));
    captured_file_log_len = 0;
    save_logs_to_file();
    TEST_ASSERT_EQUAL_UINT(tail_len + 4, captured_file_log_len);
    TEST_ASSERT_EQUAL_MEMORY("WRAP-END-MARKER!post", captured_file_log, tail_len + 4);
}

static void test_log_truncate_files_clears_log_and_advances_file_idx(void) {
    conf_get_fake.return_val = 1;
    TEST_ASSERT_TRUE(log_write("stale-before-truncate\n", 22));

    RESET_FAKE(usb_msc_ensure_ejected);
    RESET_FAKE(i2c_external_slave_pause);
    RESET_FAKE(i2c_external_slave_resume);
    RESET_FAKE(f_open);
    RESET_FAKE(f_close);
    RESET_FAKE(f_unlink);
    i2c_external_slave_pause_fake.return_val = true;
    f_open_fake.return_val = FR_OK;
    f_close_fake.return_val = FR_OK;
    f_unlink_fake.return_val = FR_NO_FILE; /* missing .1 is still OK */

    TEST_ASSERT_TRUE(log_truncate_files());
    TEST_ASSERT_EQUAL_UINT(1, usb_msc_ensure_ejected_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, i2c_external_slave_pause_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, i2c_external_slave_resume_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, f_open_fake.call_count);
    TEST_ASSERT_EQUAL_STRING(LOG_FILE_PATH, f_open_fake.arg1_val);
    TEST_ASSERT_EQUAL_HEX8(FA_CREATE_ALWAYS | FA_WRITE, f_open_fake.arg2_val);
    TEST_ASSERT_EQUAL_UINT(1, f_unlink_fake.call_count);
    TEST_ASSERT_EQUAL_STRING(LOG_FILE_ROTATED_PATH, f_unlink_fake.arg0_val);

    /* file_idx was advanced so previously buffered bytes are NOT rewritten */
    RESET_FAKE(f_open);
    f_open_fake.return_val = FR_OK;
    save_logs_to_file();
    TEST_ASSERT_EQUAL_UINT(0, f_open_fake.call_count);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_log_copy_ring_buffer_unwrapped_preserves_file_idx);
    RUN_TEST(test_debug_log_unsynced_pre_2000_timestamp_clamps_safely);
    RUN_TEST(test_debug_log_negative_timestamp_clamps_to_zero);
    RUN_TEST(test_debug_log_overlong_message_truncates_without_overread);
    RUN_TEST(test_debug_log_post_2000_timestamp_formats_accurately);
    RUN_TEST(test_log_write_uses_irq_lock_and_restores);
    RUN_TEST(test_log_write_rejects_full_and_oversized_without_wraparound);
    RUN_TEST(test_ring_buffer_wrap_around_preserves_data_without_oob_read);
    RUN_TEST(test_process_log_task_defers_flush_while_upload_active);
    RUN_TEST(test_save_logs_appends_without_rotation_at_exact_max_size);
    RUN_TEST(test_save_logs_rotates_when_exceeding_max_size);
    RUN_TEST(test_save_logs_rotation_failure_preserves_ring_buffer_and_resumes_i2c);
    RUN_TEST(test_log_copy_ring_buffer_wrapped_is_chronological);
    RUN_TEST(test_log_truncate_files_clears_log_and_advances_file_idx);
    return UNITY_END();
}
