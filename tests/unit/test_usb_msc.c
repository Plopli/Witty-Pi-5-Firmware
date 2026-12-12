#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "usb_msc_device.h"
#include "flash.h"
#include "fatfs_disk.h"
#include "conf.h"
#include "script.h"
#include "led.h"
#include "log.h"
#include "tusb.h"

DEFINE_FFF_GLOBALS;

extern int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer, uint32_t bufsize);
extern int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer, uint32_t bufsize);

FAKE_VALUE_FUNC(bool, flash_fatfs_read_offset, uint32_t, uint32_t, uint8_t *, size_t);
FAKE_VALUE_FUNC(bool, flash_fatfs_write_offset, uint32_t, uint32_t, const uint8_t *, size_t);
FAKE_VALUE_FUNC(bool, is_fatfs_mounted);
FAKE_VALUE_FUNC(bool, unmount_fatfs);
FAKE_VALUE_FUNC(bool, mount_fatfs);
FAKE_VALUE_FUNC(bool, load_script, bool);
FAKE_VALUE_FUNC(bool, tud_msc_set_sense, uint8_t, uint8_t, uint8_t, uint8_t);

void debug_log(const char *fmt, ...) {
    (void)fmt;
}

void setUp(void) {
    mock_pico_reset();

    RESET_FAKE(flash_fatfs_read_offset);
    RESET_FAKE(flash_fatfs_write_offset);
    RESET_FAKE(is_fatfs_mounted);
    RESET_FAKE(unmount_fatfs);
    RESET_FAKE(mount_fatfs);
    RESET_FAKE(load_script);
    RESET_FAKE(tud_msc_set_sense);
    FFF_RESET_HISTORY();

    flash_fatfs_read_offset_fake.return_val = true;
    flash_fatfs_write_offset_fake.return_val = true;
    tud_msc_set_sense_fake.return_val = true;

    /* Ensure device starts loaded (not ejected) */
    tud_msc_start_stop_cb(0, 0, true, true);
}

void tearDown(void) {
}

static void test_read10_forwards_nonzero_offset(void) {
    uint8_t buf[64] = {0};

    int32_t rc = tud_msc_read10_cb(0, 3, 256, buf, sizeof(buf));

    TEST_ASSERT_EQUAL_INT32(64, rc);
    TEST_ASSERT_EQUAL_UINT(1, flash_fatfs_read_offset_fake.call_count);
    TEST_ASSERT_EQUAL_UINT32(3, flash_fatfs_read_offset_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT32(256, flash_fatfs_read_offset_fake.arg1_val);
    TEST_ASSERT_EQUAL_PTR(buf, flash_fatfs_read_offset_fake.arg2_val);
    TEST_ASSERT_EQUAL_UINT(64, flash_fatfs_read_offset_fake.arg3_val);
}

static void test_write10_forwards_nonzero_offset(void) {
    uint8_t buf[128] = {0x5A};

    int32_t rc = tud_msc_write10_cb(0, 4, 128, buf, sizeof(buf));

    TEST_ASSERT_EQUAL_INT32(128, rc);
    TEST_ASSERT_EQUAL_UINT(1, flash_fatfs_write_offset_fake.call_count);
    TEST_ASSERT_EQUAL_UINT32(4, flash_fatfs_write_offset_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT32(128, flash_fatfs_write_offset_fake.arg1_val);
    TEST_ASSERT_EQUAL_PTR(buf, flash_fatfs_write_offset_fake.arg2_val);
    TEST_ASSERT_EQUAL_UINT(128, flash_fatfs_write_offset_fake.arg3_val);
}

static void test_read_and_write_reject_multi_sector_end_of_disk_oob(void) {
    uint8_t buf[1024] = {0};

    TEST_ASSERT_EQUAL_INT32(-1, tud_msc_read10_cb(0, FAT_BLOCK_NUM - 1, 0, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_UINT(0, flash_fatfs_read_offset_fake.call_count);
    TEST_ASSERT_EQUAL_UINT8(SCSI_SENSE_ILLEGAL_REQUEST, tud_msc_set_sense_fake.arg1_val);

    RESET_FAKE(tud_msc_set_sense);
    TEST_ASSERT_EQUAL_INT32(-1, tud_msc_write10_cb(0, FAT_BLOCK_NUM - 1, 0, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_UINT(0, flash_fatfs_write_offset_fake.call_count);
    TEST_ASSERT_EQUAL_UINT8(SCSI_SENSE_ILLEGAL_REQUEST, tud_msc_set_sense_fake.arg1_val);
}

static void test_read_and_write_reject_offset_overflow_and_oob(void) {
    uint8_t buf[512] = {0};

    TEST_ASSERT_EQUAL_INT32(-1, tud_msc_read10_cb(0, FAT_BLOCK_NUM - 1, 256, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_INT32(-1, tud_msc_read10_cb(0, 1, UINT32_MAX, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_UINT(0, flash_fatfs_read_offset_fake.call_count);

    TEST_ASSERT_EQUAL_INT32(-1, tud_msc_write10_cb(0, FAT_BLOCK_NUM - 1, 256, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_INT32(-1, tud_msc_write10_cb(0, 1, UINT32_MAX, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_UINT(0, flash_fatfs_write_offset_fake.call_count);
}

static void test_zero_length_transfer_at_valid_lba_succeeds(void) {
    TEST_ASSERT_EQUAL_INT32(0, tud_msc_read10_cb(0, 0, 0, NULL, 0));
    TEST_ASSERT_EQUAL_UINT(1, flash_fatfs_read_offset_fake.call_count);
}

static void test_write10_unmounts_before_and_remounts_after_flash_write(void) {
    uint8_t buf[64] = {0x11};
    is_fatfs_mounted_fake.return_val = true;
    unmount_fatfs_fake.return_val = true;
    mount_fatfs_fake.return_val = true;

    int32_t rc = tud_msc_write10_cb(0, 2, 0, buf, sizeof(buf));

    TEST_ASSERT_EQUAL_INT32(64, rc);
    TEST_ASSERT_EQUAL_UINT(1, unmount_fatfs_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, flash_fatfs_write_offset_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, mount_fatfs_fake.call_count);
    TEST_ASSERT_EQUAL_PTR((void *)is_fatfs_mounted, fff.call_history[0]);
    TEST_ASSERT_EQUAL_PTR((void *)unmount_fatfs, fff.call_history[1]);
    TEST_ASSERT_EQUAL_PTR((void *)flash_fatfs_write_offset, fff.call_history[2]);
    TEST_ASSERT_EQUAL_PTR((void *)mount_fatfs, fff.call_history[3]);
}

static void test_write10_skips_unmount_remount_when_fatfs_unmounted(void) {
    uint8_t buf[64] = {0x22};
    is_fatfs_mounted_fake.return_val = false;

    int32_t rc = tud_msc_write10_cb(0, 2, 0, buf, sizeof(buf));

    TEST_ASSERT_EQUAL_INT32(64, rc);
    TEST_ASSERT_EQUAL_UINT(0, unmount_fatfs_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, mount_fatfs_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, flash_fatfs_write_offset_fake.call_count);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_read10_forwards_nonzero_offset);
    RUN_TEST(test_write10_forwards_nonzero_offset);
    RUN_TEST(test_read_and_write_reject_multi_sector_end_of_disk_oob);
    RUN_TEST(test_read_and_write_reject_offset_overflow_and_oob);
    RUN_TEST(test_zero_length_transfer_at_valid_lba_succeeds);
    RUN_TEST(test_write10_unmounts_before_and_remounts_after_flash_write);
    RUN_TEST(test_write10_skips_unmount_remount_when_fatfs_unmounted);
    return UNITY_END();
}
