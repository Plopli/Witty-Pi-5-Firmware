#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "flash.h"
#include "hardware/watchdog.h"
#include "i2c.h"
#include "led.h"
#include "log.h"

DEFINE_FFF_GLOBALS;

#define MOCK_FLASH_FAT_SECTORS 4u

uint8_t mock_flash_mem[FLASH_FAT_OFFSET + MOCK_FLASH_FAT_SECTORS * FLASH_SECTOR_SIZE];

static uint32_t erase_call_count = 0;
static uint32_t program_call_count = 0;

FAKE_VOID_FUNC(control_led, bool, int);
FAKE_VALUE_FUNC(bool, i2c_external_slave_pause);
FAKE_VOID_FUNC(i2c_external_slave_resume);
FAKE_VOID_FUNC(watchdog_update);

void debug_log(const char *fmt, ...) {
    (void)fmt;
}

void flash_range_erase(uint32_t flash_offs, size_t count) {
    erase_call_count++;
    TEST_ASSERT_TRUE(flash_offs >= FLASH_FAT_OFFSET);
    TEST_ASSERT_TRUE((size_t)flash_offs + count <= sizeof(mock_flash_mem));
    memset(&mock_flash_mem[flash_offs], 0xFF, count);
}

void flash_range_program(uint32_t flash_offs, const uint8_t *data, size_t count) {
    program_call_count++;
    TEST_ASSERT_TRUE(flash_offs >= FLASH_FAT_OFFSET);
    TEST_ASSERT_TRUE((size_t)flash_offs + count <= sizeof(mock_flash_mem));
    memcpy(&mock_flash_mem[flash_offs], data, count);
}

void setUp(void) {
    mock_pico_reset();
    erase_call_count = 0;
    program_call_count = 0;

    for (size_t i = 0; i < sizeof(mock_flash_mem); i++) {
        mock_flash_mem[i] = (uint8_t)(i & 0xFFu);
    }

    RESET_FAKE(control_led);
    RESET_FAKE(i2c_external_slave_pause);
    RESET_FAKE(i2c_external_slave_resume);
    RESET_FAKE(watchdog_update);
    FFF_RESET_HISTORY();
}

void tearDown(void) {
}

static void test_flash_fatfs_read_offset_reads_exact_bytes(void) {
    uint8_t out[16] = {0};

    TEST_ASSERT_TRUE(flash_fatfs_read_offset(2, 128, out, sizeof(out)));

    size_t addr = FLASH_FAT_OFFSET + 2u * FAT_BLOCK_SIZE + 128u;
    TEST_ASSERT_EQUAL_MEMORY(&mock_flash_mem[addr], out, sizeof(out));
}

static void test_flash_fatfs_write_offset_crosses_sector_boundary_preserving_neighbors(void) {
    uint8_t payload[600];
    for (size_t i = 0; i < sizeof(payload); i++) {
        payload[i] = (uint8_t)(0xA0u ^ (i & 0x1Fu));
    }

    /* Block 7 = offset 3584; +212 bytes = 3796 inside 4096-byte sector 0, so 600 bytes crosses into sector 1 */
    TEST_ASSERT_TRUE(flash_fatfs_write_offset(7, 212, payload, sizeof(payload)));
    TEST_ASSERT_EQUAL_UINT32(2, erase_call_count);
    TEST_ASSERT_EQUAL_UINT32(2, program_call_count);

    size_t write_start = FLASH_FAT_OFFSET + 3796u;
    TEST_ASSERT_EQUAL_MEMORY(payload, &mock_flash_mem[write_start], sizeof(payload));

    /* Untouched bytes immediately before and after must remain original pattern */
    for (size_t i = FLASH_FAT_OFFSET; i < write_start; i++) {
        TEST_ASSERT_EQUAL_UINT8((uint8_t)(i & 0xFFu), mock_flash_mem[i]);
    }
    for (size_t i = write_start + sizeof(payload); i < sizeof(mock_flash_mem); i++) {
        TEST_ASSERT_EQUAL_UINT8((uint8_t)(i & 0xFFu), mock_flash_mem[i]);
    }
}

static void test_flash_fatfs_write_offset_zero_size_is_noop(void) {
    uint8_t dummy = 0;
    TEST_ASSERT_TRUE(flash_fatfs_write_offset(0, 0, &dummy, 0));
    TEST_ASSERT_EQUAL_UINT32(0, erase_call_count);
    TEST_ASSERT_EQUAL_UINT32(0, program_call_count);
}

static void test_flash_fatfs_oob_and_negative_block_rejected_without_erase(void) {
    uint8_t buf[1024] = {0};

    TEST_ASSERT_FALSE(flash_fatfs_read(-1, buf, sizeof(buf)));
    TEST_ASSERT_FALSE(flash_fatfs_write(-1, buf, sizeof(buf)));
    TEST_ASSERT_FALSE(flash_fatfs_read_offset(FAT_BLOCK_NUM - 1, 0, buf, sizeof(buf)));
    TEST_ASSERT_FALSE(flash_fatfs_write_offset(FAT_BLOCK_NUM - 1, 0, buf, sizeof(buf)));
    TEST_ASSERT_FALSE(flash_fatfs_write_offset(0, UINT32_MAX, buf, 16));
    TEST_ASSERT_EQUAL_UINT32(0, erase_call_count);
}

static void test_flash_fatfs_write_feeds_watchdog_per_sector(void) {
    uint8_t payload[600];
    memset(payload, 0x5A, sizeof(payload));

    /* Crosses sector 0 and sector 1 boundary -> 2 sectors written, 2 watchdog feeds */
    TEST_ASSERT_TRUE(flash_fatfs_write_offset(7, 212, payload, sizeof(payload)));
    TEST_ASSERT_EQUAL_UINT32(2, erase_call_count);
    TEST_ASSERT_EQUAL_UINT(2, watchdog_update_fake.call_count);

    /* Three full sectors -> 3 watchdog feeds */
    RESET_FAKE(watchdog_update);
    uint8_t big[3 * FLASH_SECTOR_SIZE];
    memset(big, 0x33, sizeof(big));
    TEST_ASSERT_TRUE(flash_fatfs_write_offset(0, 0, big, sizeof(big)));
    TEST_ASSERT_EQUAL_UINT(3, watchdog_update_fake.call_count);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_flash_fatfs_read_offset_reads_exact_bytes);
    RUN_TEST(test_flash_fatfs_write_offset_crosses_sector_boundary_preserving_neighbors);
    RUN_TEST(test_flash_fatfs_write_offset_zero_size_is_noop);
    RUN_TEST(test_flash_fatfs_oob_and_negative_block_rejected_without_erase);
    RUN_TEST(test_flash_fatfs_write_feeds_watchdog_per_sector);
    return UNITY_END();
}
