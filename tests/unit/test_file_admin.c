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
FAKE_VALUE_FUNC(size_t, i2c_get_download_buffer_len);
FAKE_VOID_FUNC(i2c_set_download_buffer_index, int);
FAKE_VALUE_FUNC(const char *, i2c_get_dir_path, uint8_t);
FAKE_VALUE_FUNC(uint8_t, i2c_get_ext_param);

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
FAKE_VALUE_FUNC(size_t, log_copy_ring_buffer, uint8_t *, size_t);
FAKE_VALUE_FUNC(bool, log_truncate_files);

static unsigned int debug_log_calls = 0;

void debug_log(const char *fmt, ...) {
    (void)fmt;
    debug_log_calls++;
}

void setUp(void) {
    mock_pico_reset();
    debug_log_calls = 0;
    memset(fake_upload_buf, 0, sizeof(fake_upload_buf));
    memset(fake_download_buf, 0, sizeof(fake_download_buf));

    RESET_FAKE(i2c_is_upload_buffer_overflowed);
    RESET_FAKE(i2c_get_upload_buffer);
    RESET_FAKE(i2c_get_upload_buffer_len);
    RESET_FAKE(i2c_unpack_filename);
    RESET_FAKE(i2c_get_download_buffer);
    RESET_FAKE(i2c_calculate_crc8);
    RESET_FAKE(i2c_set_download_buffer_len);
    RESET_FAKE(i2c_get_download_buffer_len);
    RESET_FAKE(i2c_set_download_buffer_index);
    RESET_FAKE(i2c_get_dir_path);
    RESET_FAKE(i2c_get_ext_param);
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
    RESET_FAKE(log_copy_ring_buffer);
    RESET_FAKE(log_truncate_files);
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

static UINT fake_bw_full = 1;

static FRESULT fake_f_write_full_but_error(FIL *fp, const void *src, UINT len, UINT *written) {
    (void)fp;
    (void)src;
    if (written) {
        *written = fake_bw_full ? len : 0;
    }
    return FR_INT_ERR;
}

static FRESULT fake_f_write_full_ok(FIL *fp, const void *src, UINT len, UINT *written) {
    (void)fp;
    (void)src;
    if (written) {
        *written = len;
    }
    return FR_OK;
}

static void prepare_valid_upload_packet(void) {
    const char *pkt = "<test.wpi|ON M5|AA>";
    size_t len = strlen(pkt);
    memcpy(fake_upload_buf, pkt, len);
    i2c_is_upload_buffer_overflowed_fake.return_val = false;
    i2c_get_upload_buffer_len_fake.return_val = len;
    i2c_calculate_crc8_fake.return_val = 0xAA;
    f_open_fake.return_val = FR_OK;
}

static void test_upload_fails_when_f_write_or_f_close_fails(void) {
    prepare_valid_upload_packet();
    fake_bw_full = 1;
    f_write_fake.custom_fake = fake_f_write_full_but_error;
    f_close_fake.return_val = FR_OK;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_IO_ERROR, file_admin_upload(4));

    prepare_valid_upload_packet();
    f_write_fake.custom_fake = fake_f_write_full_ok;
    f_close_fake.return_val = FR_INT_ERR;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_IO_ERROR, file_admin_upload(4));

    prepare_valid_upload_packet();
    f_write_fake.custom_fake = fake_f_write_full_ok;
    f_close_fake.return_val = FR_OK;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_upload(4));
}

static uint8_t fake_ram_src[5000];
static size_t fake_ram_src_len = 0;

static size_t fake_copy_ram(uint8_t *dst, size_t max_len) {
    size_t n = (fake_ram_src_len > max_len) ? max_len : fake_ram_src_len;
    memcpy(dst, fake_ram_src, n);
    return n;
}

static uint8_t real_crc8(const uint8_t *data, size_t len) {
    uint8_t crc = 0x00;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int j = 0; j < 8; j++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static void test_log_ram_snapshot_streams_multi_chunk_without_fatfs(void) {
    fake_ram_src_len = 4500;
    for (size_t i = 0; i < fake_ram_src_len; i++) {
        fake_ram_src[i] = (uint8_t)('A' + (i % 26));
    }
    log_copy_ring_buffer_fake.custom_fake = fake_copy_ram;
    i2c_calculate_crc8_fake.custom_fake = real_crc8;

    /* Chunk 1: 4000 bytes */
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_log_ram_snapshot());
    TEST_ASSERT_TRUE(file_admin_download_is_active());
    TEST_ASSERT_EQUAL_UINT(0, f_stat_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, f_open_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, save_logs_to_file_if_urgent_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(4010, i2c_set_download_buffer_len_fake.arg0_val);
    TEST_ASSERT_EQUAL_MEMORY("<0FA0|", fake_download_buf, 6);
    TEST_ASSERT_EQUAL_MEMORY(fake_ram_src, &fake_download_buf[6], 4000);
    TEST_ASSERT_EQUAL_CHAR('>', fake_download_buf[4009]);

    /* Chunk 2: remaining 500 bytes (0x01F4) */
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_load_chunk());
    TEST_ASSERT_EQUAL_UINT(510, i2c_set_download_buffer_len_fake.arg0_val);
    TEST_ASSERT_EQUAL_MEMORY("<01F4|", fake_download_buf, 6);
    TEST_ASSERT_EQUAL_MEMORY(fake_ram_src + 4000, &fake_download_buf[6], 500);
    TEST_ASSERT_EQUAL_CHAR('>', fake_download_buf[509]);

    /* Chunk 3: EOF packet <0000||HH> */
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_load_chunk());
    TEST_ASSERT_FALSE(file_admin_download_is_active());
    TEST_ASSERT_EQUAL_UINT(10, i2c_set_download_buffer_len_fake.arg0_val);
    TEST_ASSERT_EQUAL_MEMORY("<0000||", fake_download_buf, 7);
    TEST_ASSERT_EQUAL_CHAR('>', fake_download_buf[9]);
    TEST_ASSERT_EQUAL_UINT(0, f_open_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, save_logs_to_file_if_urgent_fake.call_count);
}

static UINT fake_stat_fsize = 0;
static FRESULT fake_stat_res = FR_OK;

static FRESULT fake_f_stat_tail(const char *path, FILINFO *info) {
    (void)path;
    if (fake_stat_res == FR_OK && info) {
        memset(info, 0, sizeof(*info));
        info->fsize = fake_stat_fsize;
    }
    return fake_stat_res;
}

static FRESULT fake_f_read_tail(FIL *fp, void *dst, UINT len, UINT *read_bytes) {
    (void)fp;
    memset(dst, 'T', len);
    if (read_bytes) *read_bytes = len;
    return FR_OK;
}

static void test_log_tail_seeks_default_custom_small_and_missing(void) {
    f_stat_fake.custom_fake = fake_f_stat_tail;
    f_open_fake.return_val = FR_OK;
    f_lseek_fake.return_val = FR_OK;
    f_close_fake.return_val = FR_OK;
    f_read_fake.custom_fake = fake_f_read_tail;

    /* Missing file -> FILE_NOT_FOUND */
    fake_stat_res = FR_NO_FILE;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_FILE_NOT_FOUND, file_admin_log_tail());

    /* I2C_EXT_PARAM == 0 -> default 8 KiB tail */
    fake_stat_res = FR_OK;
    fake_stat_fsize = 20000;
    i2c_get_ext_param_fake.return_val = 0;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_log_tail());
    TEST_ASSERT_EQUAL_UINT(1, f_lseek_fake.call_count);
    TEST_ASSERT_EQUAL_UINT32(20000u - 8192u, f_lseek_fake.arg1_val);

    /* I2C_EXT_PARAM == 1 -> last 1024 B */
    RESET_FAKE(f_lseek);
    f_lseek_fake.return_val = FR_OK;
    i2c_get_ext_param_fake.return_val = 1;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_log_tail());
    TEST_ASSERT_EQUAL_UINT(1, f_lseek_fake.call_count);
    TEST_ASSERT_EQUAL_UINT32(20000u - 1024u, f_lseek_fake.arg1_val);
    TEST_ASSERT_EQUAL_UINT(1034, i2c_set_download_buffer_len_fake.arg0_val);

    /* File smaller than tail_kb -> starts at offset 0 (no lseek) */
    RESET_FAKE(f_lseek);
    f_lseek_fake.return_val = FR_OK;
    fake_stat_fsize = 500;
    i2c_get_ext_param_fake.return_val = 1;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_log_tail());
    TEST_ASSERT_EQUAL_UINT(0, f_lseek_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(510, i2c_set_download_buffer_len_fake.arg0_val);
}

static void test_log_truncate_clears_active_log_download_and_propagates_status(void) {
    f_stat_fake.custom_fake = fake_f_stat_tail;
    fake_stat_res = FR_OK;
    fake_stat_fsize = 20000;
    f_open_fake.return_val = FR_OK;
    f_lseek_fake.return_val = FR_OK;
    f_close_fake.return_val = FR_OK;
    f_read_fake.custom_fake = fake_f_read_tail;
    i2c_get_ext_param_fake.return_val = 8;

    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_log_tail());
    TEST_ASSERT_TRUE(file_admin_download_is_active());

    log_truncate_files_fake.return_val = true;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_log_truncate());
    TEST_ASSERT_EQUAL_UINT(1, log_truncate_files_fake.call_count);
    TEST_ASSERT_FALSE(file_admin_download_is_active());
    TEST_ASSERT_EQUAL_UINT(0, i2c_set_download_buffer_len_fake.arg0_val);

    log_truncate_files_fake.return_val = false;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_IO_ERROR, file_admin_log_truncate());
}

static size_t fake_staged_dl_len = 0;
static void track_dl_len(size_t len) { fake_staged_dl_len = len; }
static size_t get_tracked_dl_len(void) { return fake_staged_dl_len; }

static void test_download_resend_rewinds_without_advancing_offset(void) {
    fake_staged_dl_len = 0;
    i2c_set_download_buffer_len_fake.custom_fake = track_dl_len;
    i2c_get_download_buffer_len_fake.custom_fake = get_tracked_dl_len;

    /* No active/staged download -> INVALID_PACKET */
    file_admin_clear_download_state();
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_INVALID_PACKET, file_admin_download_resend());

    /* Stage multi-chunk RAM snapshot (4500 B -> chunk 1 = 4000 B, chunk 2 = 500 B) */
    fake_ram_src_len = 4500;
    for (size_t i = 0; i < fake_ram_src_len; i++) {
        fake_ram_src[i] = (uint8_t)('0' + (i % 10));
    }
    log_copy_ring_buffer_fake.custom_fake = fake_copy_ram;
    i2c_calculate_crc8_fake.custom_fake = real_crc8;

    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_log_ram_snapshot());
    TEST_ASSERT_EQUAL_UINT(4010, fake_staged_dl_len);

    /* Simulate host reading part of chunk 1, then requesting resend */
    RESET_FAKE(i2c_set_download_buffer_index);
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_download_resend());
    TEST_ASSERT_EQUAL_UINT(1, i2c_set_download_buffer_index_fake.call_count);
    TEST_ASSERT_EQUAL_INT(0, i2c_set_download_buffer_index_fake.arg0_val);
    TEST_ASSERT_EQUAL_MEMORY("<0FA0|", fake_download_buf, 6);

    /* Next chunk still advances cleanly to chunk 2 (500 B = 0x01F4) */
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_load_chunk());
    TEST_ASSERT_EQUAL_UINT(510, fake_staged_dl_len);
    TEST_ASSERT_EQUAL_MEMORY("<01F4|", fake_download_buf, 6);
}

static bool fake_unpack_filename_ok(const uint8_t *in, size_t len, char *out, size_t out_sz) {
    (void)in;
    (void)len;
    strncpy(out, "sched.wpi", out_sz);
    out[out_sz - 1] = '\0';
    return true;
}

static void test_quiet_inspection_downloads_emit_zero_debug_logs(void) {
    fake_staged_dl_len = 0;
    i2c_set_download_buffer_len_fake.custom_fake = track_dl_len;
    i2c_get_download_buffer_len_fake.custom_fake = get_tracked_dl_len;
    i2c_calculate_crc8_fake.custom_fake = real_crc8;

    /* 1. Memory download (0xB065 OTA_INFO) + EOF + resend -> zero logs */
    const uint8_t json[] = "{\"ota_state\":\"idle\"}";
    debug_log_calls = 0;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_stage_memory_download(json, sizeof(json) - 1u));
    TEST_ASSERT_TRUE(file_admin_download_is_quiet());
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_load_chunk());
    TEST_ASSERT_FALSE(file_admin_download_is_active());
    TEST_ASSERT_TRUE(file_admin_download_is_quiet());
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_download_resend());
    TEST_ASSERT_EQUAL_UINT(0u, debug_log_calls);

    /* 2. RAM log snapshot (0xA661) multi-chunk + EOF -> zero logs */
    fake_ram_src_len = 4200;
    memset(fake_ram_src, 'L', fake_ram_src_len);
    log_copy_ring_buffer_fake.custom_fake = fake_copy_ram;
    debug_log_calls = 0;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_log_ram_snapshot());
    TEST_ASSERT_TRUE(file_admin_download_is_quiet());
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_load_chunk());
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_load_chunk());
    TEST_ASSERT_EQUAL_UINT(0u, debug_log_calls);

    /* 3. Log tail (0xA762) + EOF -> zero logs */
    f_stat_fake.custom_fake = fake_f_stat_tail;
    fake_stat_res = FR_OK;
    fake_stat_fsize = 500;
    f_open_fake.return_val = FR_OK;
    f_lseek_fake.return_val = FR_OK;
    f_close_fake.return_val = FR_OK;
    f_read_fake.custom_fake = fake_f_read_tail;
    i2c_get_ext_param_fake.return_val = 8;
    debug_log_calls = 0;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_log_tail());
    TEST_ASSERT_TRUE(file_admin_download_is_quiet());
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_load_chunk());
    TEST_ASSERT_EQUAL_UINT(0u, debug_log_calls);

    /* 4. Normal file download (0xA456) is NOT quiet and logs start/chunk/complete */
    i2c_is_upload_buffer_overflowed_fake.return_val = false;
    i2c_unpack_filename_fake.custom_fake = fake_unpack_filename_ok;
    fake_stat_fsize = 100;
    debug_log_calls = 0;
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_download(4));
    TEST_ASSERT_FALSE(file_admin_download_is_quiet());
    TEST_ASSERT_EQUAL_UINT8(ADMIN_STATUS_OK, file_admin_load_chunk());
    TEST_ASSERT_EQUAL_UINT(3u, debug_log_calls);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_download_rejects_when_upload_buffer_overflowed);
    RUN_TEST(test_delete_rejects_when_upload_buffer_overflowed);
    RUN_TEST(test_download_passes_bounded_sizes_and_rejects_invalid_packet);
    RUN_TEST(test_delete_passes_bounded_sizes_and_rejects_invalid_packet);
    RUN_TEST(test_upload_fails_when_f_write_or_f_close_fails);
    RUN_TEST(test_log_ram_snapshot_streams_multi_chunk_without_fatfs);
    RUN_TEST(test_log_tail_seeks_default_custom_small_and_missing);
    RUN_TEST(test_log_truncate_clears_active_log_download_and_propagates_status);
    RUN_TEST(test_download_resend_rewinds_without_advancing_offset);
    RUN_TEST(test_quiet_inspection_downloads_emit_zero_debug_logs);
    return UNITY_END();
}
