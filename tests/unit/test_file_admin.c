#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "file_admin.h"
#include "i2c.h"
#include "fatfs_disk.h"
#include "usb_msc_device.h"
#include "script.h"
#include "log.h"
#include "ff.h"

DEFINE_FFF_GLOBALS;

static uint8_t fake_upload_buf[4096];
static uint8_t fake_download_buf[4096];

FAKE_VALUE_FUNC(bool, i2c_is_upload_buffer_overflowed);
FAKE_VALUE_FUNC(uint8_t *, i2c_get_upload_buffer);
FAKE_VALUE_FUNC(size_t, i2c_get_upload_buffer_len);
FAKE_VALUE_FUNC(bool, i2c_unpack_filename, const uint8_t *, size_t, char *, size_t);
FAKE_VALUE_FUNC(uint8_t *, i2c_get_download_buffer);
FAKE_VALUE_FUNC(uint8_t, i2c_calculate_crc8, const uint8_t *, size_t);
FAKE_VOID_FUNC(i2c_set_download_buffer_len, size_t);
FAKE_VOID_FUNC(i2c_set_download_buffer_index, int);
FAKE_VALUE_FUNC(const char *, i2c_get_dir_path, uint8_t);

FAKE_VALUE_FUNC(FRESULT, f_open, FIL *, const char *, BYTE);
FAKE_VALUE_FUNC(FRESULT, f_close, FIL *);
FAKE_VALUE_FUNC(FRESULT, f_read, FIL *, void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_write, FIL *, const void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_lseek, FIL *, DWORD);
FAKE_VALUE_FUNC(FRESULT, f_stat, const char *, FILINFO *);

FAKE_VOID_FUNC(usb_msc_ensure_ejected);
FAKE_VALUE_FUNC(bool, file_exists, const char *);
FAKE_VALUE_FUNC(bool, file_delete, const char *);
FAKE_VALUE_FUNC(bool, is_script_in_use);
FAKE_VOID_FUNC(save_logs_to_file_if_urgent);

void debug_log(const char *fmt, ...) {
    (void)fmt;
}

void setUp(void) {
    mock_pico_reset();
    memset(fake_upload_buf, 0, sizeof(fake_upload_buf));
    memset(fake_download_buf, 0, sizeof(fake_download_buf));

    RESET_FAKE(i2c_is_upload_buffer_overflowed);
    RESET_FAKE(i2c_get_upload_buffer);
    RESET_FAKE(i2c_get_upload_buffer_len);
    RESET_FAKE(i2c_unpack_filename);
    RESET_FAKE(i2c_get_download_buffer);
    RESET_FAKE(i2c_calculate_crc8);
    RESET_FAKE(i2c_set_download_buffer_len);
    RESET_FAKE(i2c_set_download_buffer_index);
    RESET_FAKE(i2c_get_dir_path);
    RESET_FAKE(f_open);
    RESET_FAKE(f_close);
    RESET_FAKE(f_read);
    RESET_FAKE(f_write);
    RESET_FAKE(f_lseek);
    RESET_FAKE(f_stat);
    RESET_FAKE(usb_msc_ensure_ejected);
    RESET_FAKE(file_exists);
    RESET_FAKE(file_delete);
    RESET_FAKE(is_script_in_use);
    RESET_FAKE(save_logs_to_file_if_urgent);
    FFF_RESET_HISTORY();

    i2c_get_upload_buffer_fake.return_val = fake_upload_buf;
    i2c_get_download_buffer_fake.return_val = fake_download_buf;
    i2c_get_dir_path_fake.return_val = "/schedule";
}

void tearDown(void) {
}

static void test_download_rejects_when_upload_buffer_overflowed(void) {
    i2c_is_upload_buffer_overflowed_fake.return_val = true;

    uint8_t status = file_admin_download(4);

    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_INVALID_PACKET, status);
    TEST_ASSERT_EQUAL_UINT(0, i2c_unpack_filename_fake.call_count);
}

static void test_delete_rejects_when_upload_buffer_overflowed(void) {
    i2c_is_upload_buffer_overflowed_fake.return_val = true;

    uint8_t status = file_admin_delete(4);

    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_INVALID_PACKET, status);
    TEST_ASSERT_EQUAL_UINT(0, i2c_unpack_filename_fake.call_count);
}

static void test_download_passes_bounded_sizes_and_rejects_invalid_packet(void) {
    i2c_is_upload_buffer_overflowed_fake.return_val = false;
    i2c_get_upload_buffer_len_fake.return_val = 123;
    i2c_unpack_filename_fake.return_val = false;

    uint8_t status = file_admin_download(4);

    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_INVALID_PACKET, status);
    TEST_ASSERT_EQUAL_UINT(1, i2c_unpack_filename_fake.call_count);
    TEST_ASSERT_EQUAL_PTR(fake_upload_buf, i2c_unpack_filename_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT(123, i2c_unpack_filename_fake.arg1_val);
    TEST_ASSERT_NOT_NULL(i2c_unpack_filename_fake.arg2_val);
    TEST_ASSERT_EQUAL_UINT(ADMIN_MAX_FILENAME_LEN, i2c_unpack_filename_fake.arg3_val);
}

static void test_delete_passes_bounded_sizes_and_rejects_invalid_packet(void) {
    i2c_is_upload_buffer_overflowed_fake.return_val = false;
    i2c_get_upload_buffer_len_fake.return_val = 77;
    i2c_unpack_filename_fake.return_val = false;

    uint8_t status = file_admin_delete(4);

    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_INVALID_PACKET, status);
    TEST_ASSERT_EQUAL_UINT(1, i2c_unpack_filename_fake.call_count);
    TEST_ASSERT_EQUAL_PTR(fake_upload_buf, i2c_unpack_filename_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT(77, i2c_unpack_filename_fake.arg1_val);
    TEST_ASSERT_NOT_NULL(i2c_unpack_filename_fake.arg2_val);
    TEST_ASSERT_EQUAL_UINT(ADMIN_MAX_FILENAME_LEN, i2c_unpack_filename_fake.arg3_val);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_download_rejects_when_upload_buffer_overflowed);
    RUN_TEST(test_delete_rejects_when_upload_buffer_overflowed);
    RUN_TEST(test_download_passes_bounded_sizes_and_rejects_invalid_packet);
    RUN_TEST(test_delete_passes_bounded_sizes_and_rejects_invalid_packet);
    return UNITY_END();
}
