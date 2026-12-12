#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "fatfs_disk.h"
#include "flash.h"
#include "usb_msc_device.h"
#include "log.h"
#include "ff.h"
#include "diskio.h"

DEFINE_FFF_GLOBALS;

extern DWORD get_fattime(void);

FAKE_VALUE_FUNC(bool, flash_fatfs_read, int, uint8_t *, size_t);
FAKE_VALUE_FUNC(bool, flash_fatfs_write, int, uint8_t *, size_t);
FAKE_VOID_FUNC(usb_msc_ensure_ejected);

FAKE_VALUE_FUNC(FRESULT, f_mount, FATFS *, const char *, BYTE);
FAKE_VALUE_FUNC(FRESULT, f_unmount, const char *);
FAKE_VALUE_FUNC(FRESULT, f_opendir, DIR *, const char *);
FAKE_VALUE_FUNC(FRESULT, f_closedir, DIR *);
FAKE_VALUE_FUNC(FRESULT, f_mkdir, const char *);
FAKE_VALUE_FUNC(FRESULT, f_stat, const char *, FILINFO *);
FAKE_VALUE_FUNC(FRESULT, f_unlink, const char *);
FAKE_VALUE_FUNC(FRESULT, f_open, FIL *, const char *, BYTE);
FAKE_VALUE_FUNC(FRESULT, f_read, FIL *, void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_write, FIL *, const void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_close, FIL *);

void debug_log(const char *fmt, ...) {
    (void)fmt;
}

void setUp(void) {
    mock_pico_reset();
    RESET_FAKE(flash_fatfs_read);
    RESET_FAKE(flash_fatfs_write);
    RESET_FAKE(usb_msc_ensure_ejected);
    RESET_FAKE(f_mount);
    RESET_FAKE(f_unmount);
    RESET_FAKE(f_opendir);
    RESET_FAKE(f_closedir);
    RESET_FAKE(f_mkdir);
    RESET_FAKE(f_stat);
    RESET_FAKE(f_unlink);
    RESET_FAKE(f_open);
    RESET_FAKE(f_read);
    RESET_FAKE(f_write);
    RESET_FAKE(f_close);
    FFF_RESET_HISTORY();
}

void tearDown(void) {
}

static void test_get_fattime_clamps_pre_1980_to_fat_epoch(void) {
    /* 1970-01-01 00:00:00 UTC -> tm_year == 70 (< 80), must clamp to 1980-01-01 00:00:00 */
    mock_pico_set_powman_ms(0);

    DWORD expected_epoch = ((DWORD)0 << 25) | ((DWORD)1 << 21) | ((DWORD)1 << 16);
    TEST_ASSERT_EQUAL_HEX32((uint32_t)expected_epoch, (uint32_t)get_fattime());
}

static void test_get_fattime_encodes_2026_timestamp_with_correct_precedence(void) {
    /* 2026-06-15 12:00:00 UTC => 1781524800 seconds since 1970-01-01 */
    struct tm t = {
        .tm_year = 2026 - 1900,
        .tm_mon = 5,
        .tm_mday = 15,
        .tm_hour = 12,
        .tm_min = 34,
        .tm_sec = 56,
        .tm_isdst = -1
    };
    time_t epoch = mktime(&t);
    struct tm *expected_ptr = localtime(&epoch);
    TEST_ASSERT_NOT_NULL(expected_ptr);
    struct tm expected_tm = *expected_ptr;

    mock_pico_set_powman_ms((uint64_t)epoch * 1000ULL);
    DWORD fat = get_fattime();

    uint32_t year_field = (uint32_t)((fat >> 25) & 0x7Fu);
    uint32_t mon_field = (uint32_t)((fat >> 21) & 0x0Fu);
    uint32_t day_field = (uint32_t)((fat >> 16) & 0x1Fu);
    uint32_t hour_field = (uint32_t)((fat >> 11) & 0x1Fu);
    uint32_t min_field = (uint32_t)((fat >> 5) & 0x3Fu);
    uint32_t sec2_field = (uint32_t)(fat & 0x1Fu);

    TEST_ASSERT_EQUAL_UINT32((uint32_t)(expected_tm.tm_year - 80), year_field);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)(expected_tm.tm_mon + 1), mon_field);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)expected_tm.tm_mday, day_field);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)expected_tm.tm_hour, hour_field);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)expected_tm.tm_min, min_field);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)(expected_tm.tm_sec >> 1), sec2_field);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_get_fattime_clamps_pre_1980_to_fat_epoch);
    RUN_TEST(test_get_fattime_encodes_2026_timestamp_with_correct_precedence);
    return UNITY_END();
}
