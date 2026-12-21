#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include <boot/picobin.h>
#include <boot/picoboot_constants.h>
#include <hardware/watchdog.h>
#include <pico/bootrom.h>

#include "conf.h"
#include "fatfs_disk.h"
#include "file_admin.h"
#include "flash.h"
#include "ff.h"
#include "i2c.h"
#include "log.h"
#include "main.h"
#include "ota.h"
#include "ota_crypto.h"
#include "product.h"
#include "rtc.h"
#include "script.h"
#include "usb_msc_device.h"
#include "warm_reboot.h"

DEFINE_FFF_GLOBALS;

#define TEST_SLOT_A_START  0x002000u
#define TEST_SLOT_A_SIZE   0x0F7000u  /* 988 KiB: sectors 2..248 */
#define TEST_SLOT_B_START  0x0F9000u
#define TEST_SLOT_B_SIZE   0x0F7000u  /* 988 KiB: sectors 249..495 */

uint8_t mock_flash_mem[FLASH_FAT_OFFSET];
uint8_t current_rpi_state = STATE_ON;

static uint8_t test_upload_buf[I2C_UPLOAD_BUFFER_SIZE];
static size_t test_upload_len = 0;
static bool test_upload_overflow = false;

static uint8_t test_download_buf[4096];
static int test_download_idx = 0;
static size_t test_download_len = 0;

static bool mock_partitioned = true;
static int8_t mock_active_partition = 0;
static uint8_t mock_admin_context_val = 0xFF;
static bool mock_apply_saw_ok_before_wait = false;
static bool mock_force_flash_write_fail = false;

/* --- FFF fakes for external dependencies --- */
FAKE_VALUE_FUNC(bool, warm_reboot_tbyb_is_pending);
FAKE_VOID_FUNC(warm_reboot_tbyb_mark_committed);
FAKE_VALUE_FUNC(int8_t, warm_reboot_get_active_partition);
FAKE_VOID_FUNC(warm_reboot_execute, uint32_t, uint32_t, uint32_t, bool);

FAKE_VALUE_FUNC(int, flash_explicit_buy_safe);
FAKE_VOID_FUNC(conf_sync);
FAKE_VALUE_FUNC(bool, is_log_saving_to_file);
FAKE_VOID_FUNC(save_logs_to_file);
FAKE_VOID_FUNC(save_logs_to_file_if_urgent);
FAKE_VOID_FUNC(rtc_flush_pending_powman_sync);
FAKE_VOID_FUNC(usb_msc_ensure_ejected);
FAKE_VOID_FUNC(i2c_credit_transfer_heartbeat);
FAKE_VOID_FUNC(watchdog_update);

FAKE_VALUE_FUNC(size_t, log_copy_ring_buffer, uint8_t *, size_t);
FAKE_VALUE_FUNC(bool, log_truncate_files);
FAKE_VALUE_FUNC(bool, is_script_in_use);
FAKE_VALUE_FUNC(bool, file_exists, const char *);
FAKE_VALUE_FUNC(bool, file_delete, const char *);
FAKE_VALUE_FUNC(FRESULT, f_open, FIL *, const char *, BYTE);
FAKE_VALUE_FUNC(FRESULT, f_lseek, FIL *, DWORD);
FAKE_VALUE_FUNC(FRESULT, f_read, FIL *, void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_write, FIL *, const void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_close, FIL *);
FAKE_VALUE_FUNC(FRESULT, f_stat, const char *, FILINFO *);

static unsigned int debug_log_calls = 0;

void debug_log(const char *fmt, ...) {
    (void)fmt;
    debug_log_calls++;
}

/* --- i2c.h buffer & protocol helpers for file_admin.c + ota.c --- */
uint8_t *i2c_get_upload_buffer(void) { return test_upload_buf; }
size_t i2c_get_upload_buffer_len(void) { return test_upload_len; }
bool i2c_is_upload_buffer_overflowed(void) { return test_upload_overflow; }
uint8_t *i2c_get_download_buffer(void) { return test_download_buf; }
void i2c_set_download_buffer_index(int index) { test_download_idx = index; }
void i2c_set_download_buffer_len(size_t len) { test_download_len = len; }
size_t i2c_get_download_buffer_len(void) { return test_download_len; }
const char *i2c_get_dir_path(uint8_t dir_index) { (void)dir_index; return "/"; }
bool i2c_unpack_filename(const uint8_t *in, size_t len, char *out, size_t out_sz) {
    (void)in; (void)len; (void)out; (void)out_sz;
    return false;
}
uint8_t i2c_get_ext_param(void) { return 0; }
bool i2c_is_raw_burst_active(void) { return false; }

void i2c_reset_upload_buffer(void) {
    test_upload_len = 0;
    test_upload_overflow = false;
    memset(test_upload_buf, 0, sizeof(test_upload_buf));
}

void i2c_set_admin_context(uint8_t status) {
    mock_admin_context_val = status;
}

uint8_t i2c_calculate_crc8(const uint8_t *data, size_t len) {
    uint8_t crc = 0xFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            if (crc & 0x80u) {
                crc = (uint8_t)((crc << 1) ^ 0x31u);
            } else {
                crc <<= 1;
            }
        }
    }
    return crc;
}

/* --- BootROM strong overrides matching real RP2350 A/B layout --- */
static uint32_t encode_partition_loc(uint32_t start, uint32_t size) {
    uint32_t first_sector = start / OTA_PAGE_SIZE;
    uint32_t last_sector = (start + size) / OTA_PAGE_SIZE - 1u;
    return ((first_sector << PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_LSB) & PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_BITS) |
           ((last_sector << PICOBIN_PARTITION_LOCATION_LAST_SECTOR_LSB) & PICOBIN_PARTITION_LOCATION_LAST_SECTOR_BITS);
}

int rom_get_boot_info(boot_info_t *info) {
    if (!info) {
        return 0;
    }
    memset(info, 0, sizeof(*info));
    if (!mock_partitioned) {
        info->partition = -1;
        return 0;
    }
    info->partition = mock_active_partition;
    if (warm_reboot_tbyb_is_pending_fake.return_val) {
        info->tbyb_and_update_info = BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING;
    }
    return 1;
}

int rom_get_b_partition(uint32_t pi_a) {
    if (!mock_partitioned) {
        return BOOTROM_ERROR_NOT_FOUND;
    }
    return (pi_a == 0u) ? 1 : BOOTROM_ERROR_NOT_FOUND;
}

int rom_get_partition_table_info(uint32_t *out_buffer, uint32_t out_buffer_word_size, uint32_t partition_and_flags) {
    if (!mock_partitioned || !out_buffer || out_buffer_word_size < 3u) {
        return BOOTROM_ERROR_NOT_FOUND;
    }
    uint32_t part_idx = partition_and_flags >> 24;
    out_buffer[0] = PT_INFO_PARTITION_LOCATION_AND_FLAGS | PT_INFO_SINGLE_PARTITION;
    if (part_idx == 0u) {
        out_buffer[1] = encode_partition_loc(TEST_SLOT_A_START, TEST_SLOT_A_SIZE);
        out_buffer[2] = 0u;
        return 3;
    }
    if (part_idx == 1u) {
        out_buffer[1] = encode_partition_loc(TEST_SLOT_B_START, TEST_SLOT_B_SIZE);
        out_buffer[2] = 0u;
        return 3;
    }
    return BOOTROM_ERROR_NOT_FOUND;
}

bool flash_write_4k_sector_raw(uint32_t flash_offset, const uint8_t *data_4k) {
    if (mock_force_flash_write_fail) {
        return false;
    }
    if (!data_4k || flash_offset < FLASH_OTA_MIN_OFFSET ||
        (flash_offset & (FLASH_SECTOR_SIZE - 1u)) != 0u ||
        flash_offset > FLASH_FAT_OFFSET ||
        (FLASH_FAT_OFFSET - flash_offset) < FLASH_SECTOR_SIZE) {
        return false;
    }
    memcpy(&mock_flash_mem[flash_offset], data_4k, FLASH_SECTOR_SIZE);
    return true;
}

static void custom_warm_reboot_execute(uint32_t flags, uint32_t p0, uint32_t p1, bool is_rollback) {
    (void)flags; (void)p0; (void)p1; (void)is_rollback;
    mock_apply_saw_ok_before_wait = (mock_admin_context_val == ADMIN_STATUS_OK);
}

/* --- Frame helpers --- */
static void store_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void store_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void sha256_buf(const uint8_t *data, size_t len, uint8_t out[OTA_SHA256_DIGEST_SIZE]) {
    ota_sha256_ctx_t ctx;
    ota_sha256_init(&ctx);
    ota_sha256_update(&ctx, data, len);
    ota_sha256_final(&ctx, out);
}

static void build_synthetic_image(uint8_t *img, size_t size, bool with_image_def, bool with_tbyb) {
    for (size_t i = 0; i < size; i++) {
        img[i] = (uint8_t)((i * 37u + 0x13u) & 0xFFu);
    }
    /* Valid Cortex-M33 vector table */
    store_le32(img + 0u, 0x20082000u);
    store_le32(img + 4u, 0x1000015Du);

    if (with_image_def) {
        uint16_t type_bits = with_tbyb ? 0x9021u : 0x1021u;
        size_t off = 0x138u;
        store_le32(img + off + 0u, PICOBIN_BLOCK_MARKER_START);
        store_le32(img + off + 4u, ((uint32_t)type_bits << 16) | (1u << 8) | PICOBIN_BLOCK_ITEM_1BS_IMAGE_TYPE);
        store_le32(img + off + 8u, (1u << 8) | PICOBIN_BLOCK_ITEM_2BS_LAST);
        store_le32(img + off + 12u, 0x0002B514u);
        store_le32(img + off + 16u, PICOBIN_BLOCK_MARKER_END);
    }
}

static void stage_begin_frame(uint8_t product_id, uint16_t flags, uint32_t image_size,
                              const uint8_t sha[OTA_SHA256_DIGEST_SIZE], bool corrupt_crc) {
    i2c_reset_upload_buffer();
    memcpy(test_upload_buf, "WOTA", 4u);
    test_upload_buf[4] = OTA_PROTO_VERSION;
    test_upload_buf[5] = product_id;
    store_le16(test_upload_buf + 6u, flags);
    store_le32(test_upload_buf + 8u, image_size);
    memcpy(test_upload_buf + 12u, sha, OTA_SHA256_DIGEST_SIZE);
    uint32_t crc = ota_crc32(test_upload_buf, OTA_BEGIN_FRAME_SIZE - 4u);
    if (corrupt_crc) {
        crc ^= 1u;
    }
    store_le32(test_upload_buf + OTA_BEGIN_FRAME_SIZE - 4u, crc);
    test_upload_len = OTA_BEGIN_FRAME_SIZE;
}

static void stage_page_frame(uint16_t page_index, const uint8_t *payload, uint16_t payload_len, bool corrupt_crc) {
    i2c_reset_upload_buffer();
    store_le16(test_upload_buf, page_index);
    store_le16(test_upload_buf + 2u, payload_len);
    memcpy(test_upload_buf + 4u, payload, payload_len);
    uint32_t crc = ota_crc32(test_upload_buf, 4u + payload_len);
    if (corrupt_crc) {
        crc ^= 0x80000000u;
    }
    store_le32(test_upload_buf + 4u + payload_len, crc);
    test_upload_len = (size_t)payload_len + 8u;
}

static void upload_full_image(const uint8_t *img, uint32_t image_size) {
    uint32_t total_pages = (image_size + OTA_PAGE_SIZE - 1u) / OTA_PAGE_SIZE;
    for (uint32_t p = 0u; p < total_pages; p++) {
        uint32_t off = p * OTA_PAGE_SIZE;
        uint16_t plen = (uint16_t)((image_size - off > OTA_PAGE_SIZE) ? OTA_PAGE_SIZE : (image_size - off));
        stage_page_frame((uint16_t)p, img + off, plen, false);
        TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_write_page());
    }
}

static void extract_download_chunk_payload(char *out, size_t out_sz) {
    TEST_ASSERT_TRUE(test_download_len >= 10u);
    TEST_ASSERT_EQUAL_CHAR('<', (char)test_download_buf[0]);
    TEST_ASSERT_EQUAL_CHAR('|', (char)test_download_buf[5]);
    TEST_ASSERT_EQUAL_CHAR('>', (char)test_download_buf[test_download_len - 1u]);

    /* Verify CRC-8 over <LLLL|payload| */
    uint8_t calc_crc = i2c_calculate_crc8(test_download_buf, test_download_len - 3u);
    char expected_hex[3];
    snprintf(expected_hex, sizeof(expected_hex), "%02X", calc_crc);
    TEST_ASSERT_EQUAL_CHAR(expected_hex[0], (char)test_download_buf[test_download_len - 3u]);
    TEST_ASSERT_EQUAL_CHAR(expected_hex[1], (char)test_download_buf[test_download_len - 2u]);

    char len_hex[5];
    memcpy(len_hex, test_download_buf + 1u, 4u);
    len_hex[4] = '\0';
    unsigned int payload_len = 0u;
    TEST_ASSERT_EQUAL_INT(1, sscanf(len_hex, "%x", &payload_len));
    TEST_ASSERT_TRUE(payload_len + 10u == test_download_len);
    TEST_ASSERT_TRUE(payload_len < out_sz);
    if (payload_len > 0u) {
        memcpy(out, test_download_buf + 6u, payload_len);
    }
    out[payload_len] = '\0';
}

void setUp(void) {
    mock_pico_reset();
    debug_log_calls = 0;
    memset(mock_flash_mem, 0xEE, sizeof(mock_flash_mem));
    current_rpi_state = STATE_ON;
    mock_partitioned = true;
    mock_active_partition = 0;
    mock_admin_context_val = 0xFF;
    mock_apply_saw_ok_before_wait = false;
    mock_force_flash_write_fail = false;

    i2c_reset_upload_buffer();
    test_download_idx = 0;
    test_download_len = 0;
    file_admin_clear_download_state();

    RESET_FAKE(warm_reboot_tbyb_is_pending);
    RESET_FAKE(warm_reboot_tbyb_mark_committed);
    RESET_FAKE(warm_reboot_get_active_partition);
    RESET_FAKE(warm_reboot_execute);
    RESET_FAKE(flash_explicit_buy_safe);
    RESET_FAKE(conf_sync);
    RESET_FAKE(is_log_saving_to_file);
    RESET_FAKE(save_logs_to_file);
    RESET_FAKE(save_logs_to_file_if_urgent);
    RESET_FAKE(rtc_flush_pending_powman_sync);
    RESET_FAKE(usb_msc_ensure_ejected);
    RESET_FAKE(i2c_credit_transfer_heartbeat);
    RESET_FAKE(watchdog_update);
    FFF_RESET_HISTORY();

    ota_init();
}

void tearDown(void) {
}

static void test_ota_info_stages_framed_json_for_all_boot_states(void) {
    char payload[256];
    char eof[16];

    /* Slot A active -> target 1 */
    mock_active_partition = 0;
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_info());
    extract_download_chunk_payload(payload, sizeof(payload));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"partitioned\":1"));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"active_slot\":0"));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"target_slot\":1"));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"tbyb_pending\":0"));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"slot_size\":1011712"));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"ota_state\":\"idle\""));
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, file_admin_load_chunk());
    extract_download_chunk_payload(eof, sizeof(eof));
    TEST_ASSERT_EQUAL_STRING("", eof);
    TEST_ASSERT_EQUAL_UINT(0u, debug_log_calls);

    /* Slot B active -> target 0 */
    mock_active_partition = 1;
    warm_reboot_tbyb_is_pending_fake.return_val = true;
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_info());
    extract_download_chunk_payload(payload, sizeof(payload));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"active_slot\":1"));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"target_slot\":0"));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"tbyb_pending\":1"));

    /* Unpartitioned flash */
    mock_partitioned = false;
    warm_reboot_tbyb_is_pending_fake.return_val = false;
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_info());
    extract_download_chunk_payload(payload, sizeof(payload));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"partitioned\":0"));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"active_slot\":-1"));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"target_slot\":-1"));
    TEST_ASSERT_NOT_NULL(strstr(payload, "\"slot_size\":0"));
}

static void test_ota_begin_validation(void) {
    uint8_t sha[OTA_SHA256_DIGEST_SIZE] = {0x11};

    /* Wrong product ID (Mini 0x52 on HAT+ 0x51) */
    stage_begin_frame(0x52u, OTA_FLAG_REQUIRE_TBYB, 4096u, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_begin());
    TEST_ASSERT_FALSE(ota_is_active());

    /* Bad CRC-32 */
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, 4096u, sha, true);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_begin());

    /* Bad magic / version / length */
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, 4096u, sha, false);
    test_upload_buf[0] = 'X';
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_begin());
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, 4096u, sha, false);
    test_upload_len = 47u;
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_begin());

    /* Unpartitioned flash */
    mock_partitioned = false;
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, 4096u, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_begin());
    mock_partitioned = true;

    /* Pending TBYB boot */
    warm_reboot_tbyb_is_pending_fake.return_val = true;
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, 4096u, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_begin());
    warm_reboot_tbyb_is_pending_fake.return_val = false;

    /* Non-STATE_ON */
    current_rpi_state = STATE_OFF;
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, 4096u, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_begin());
    current_rpi_state = STATE_ON;

    /* Oversize image */
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, TEST_SLOT_B_SIZE + 1u, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_FILE_TOO_LARGE, ota_handle_begin());

    /* Valid begin */
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, 4096u, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_begin());
    TEST_ASSERT_TRUE(ota_is_active());
    TEST_ASSERT_EQUAL_INT(OTA_STATE_RECEIVING, ota_get_state());
    TEST_ASSERT_EQUAL_UINT(1, usb_msc_ensure_ejected_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0u, test_upload_len);
}

static void test_ota_write_page_multipage_padding_retry_and_errors(void) {
    const uint32_t img_size = 2u * OTA_PAGE_SIZE + 2048u;
    uint8_t img[3u * OTA_PAGE_SIZE];
    uint8_t sha[OTA_SHA256_DIGEST_SIZE];
    build_synthetic_image(img, img_size, true, true);
    sha256_buf(img, img_size, sha);

    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, img_size, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_begin());

    /* Out-of-range page rejected */
    stage_page_frame(3u, img, OTA_PAGE_SIZE, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_write_page());

    /* Wrong non-final length rejected */
    stage_page_frame(0u, img, 1024u, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_write_page());

    /* Bad CRC-32 rejected, then retry of same page succeeds */
    stage_page_frame(0u, img, OTA_PAGE_SIZE, true);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_write_page());
    stage_page_frame(0u, img, OTA_PAGE_SIZE, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_write_page());

    /* Flash write failure returns ADMIN_STATUS_IO_ERROR */
    mock_force_flash_write_fail = true;
    stage_page_frame(1u, img + OTA_PAGE_SIZE, OTA_PAGE_SIZE, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_IO_ERROR, ota_handle_write_page());
    mock_force_flash_write_fail = false;

    /* Retry page 1 and write partial final page 2 (2048 bytes) */
    stage_page_frame(1u, img + OTA_PAGE_SIZE, OTA_PAGE_SIZE, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_write_page());
    stage_page_frame(2u, img + 2u * OTA_PAGE_SIZE, 2048u, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_write_page());

    TEST_ASSERT_EQUAL_MEMORY(img, &mock_flash_mem[TEST_SLOT_B_START], img_size);
    /* Trailing half of final sector must be padded with 0xFF */
    for (uint32_t i = 2048u; i < OTA_PAGE_SIZE; i++) {
        TEST_ASSERT_EQUAL_HEX8(0xFFu, mock_flash_mem[TEST_SLOT_B_START + 2u * OTA_PAGE_SIZE + i]);
    }
    TEST_ASSERT_EQUAL_UINT(3u, i2c_credit_transfer_heartbeat_fake.call_count);
}

static void test_ota_verify_checks_bitmap_sha_vectors_imagedef_and_tbyb(void) {
    const uint32_t img_size = 2u * OTA_PAGE_SIZE;
    uint8_t img[2u * OTA_PAGE_SIZE];
    uint8_t sha[OTA_SHA256_DIGEST_SIZE];

    /* 1. Missing page rejected */
    build_synthetic_image(img, img_size, true, true);
    sha256_buf(img, img_size, sha);
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, img_size, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_begin());
    stage_page_frame(0u, img, OTA_PAGE_SIZE, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_write_page());
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_verify());

    /* 2. SHA-256 mismatch rejected */
    stage_page_frame(1u, img + OTA_PAGE_SIZE, OTA_PAGE_SIZE, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_write_page());
    mock_flash_mem[TEST_SLOT_B_START + 5000u] ^= 0x01u;
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_verify());

    /* 3. Bad vector table (missing Thumb bit) rejected */
    build_synthetic_image(img, img_size, true, true);
    store_le32(img + 4u, 0x1000015Cu);
    sha256_buf(img, img_size, sha);
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, img_size, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_begin());
    upload_full_image(img, img_size);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_verify());

    /* 4. Missing IMAGE_DEF rejected */
    build_synthetic_image(img, img_size, false, false);
    sha256_buf(img, img_size, sha);
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, img_size, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_begin());
    upload_full_image(img, img_size);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_verify());

    /* 5. Missing TBYB bit rejected when require_tbyb flag is set */
    build_synthetic_image(img, img_size, true, false);
    sha256_buf(img, img_size, sha);
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, img_size, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_begin());
    upload_full_image(img, img_size);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_verify());

    /* 6. Valid synthetic TBYB image passes */
    build_synthetic_image(img, img_size, true, true);
    sha256_buf(img, img_size, sha);
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, img_size, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_begin());
    upload_full_image(img, img_size);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_verify());
    TEST_ASSERT_EQUAL_INT(OTA_STATE_VERIFIED, ota_get_state());
}

static void test_ota_apply_flushes_acks_and_calls_warm_reboot(void) {
    /* Rejected before verify */
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_apply());

    const uint32_t img_size = OTA_PAGE_SIZE;
    uint8_t img[OTA_PAGE_SIZE];
    uint8_t sha[OTA_SHA256_DIGEST_SIZE];
    build_synthetic_image(img, img_size, true, true);
    sha256_buf(img, img_size, sha);

    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, img_size, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_begin());
    upload_full_image(img, img_size);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_verify());

    /* Rejected if Pi is not ON */
    current_rpi_state = STATE_OFF;
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_INVALID_PACKET, ota_handle_apply());
    current_rpi_state = STATE_ON;

    is_log_saving_to_file_fake.return_val = true;
    warm_reboot_execute_fake.custom_fake = custom_warm_reboot_execute;

    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_apply());
    TEST_ASSERT_TRUE(mock_apply_saw_ok_before_wait);
    TEST_ASSERT_EQUAL_UINT(1u, conf_sync_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1u, save_logs_to_file_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1u, rtc_flush_pending_powman_sync_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1u, warm_reboot_execute_fake.call_count);
    TEST_ASSERT_EQUAL_HEX32(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE, warm_reboot_execute_fake.arg0_val);
    TEST_ASSERT_EQUAL_HEX32(WP5_XIP_BOOT_BASE + TEST_SLOT_B_START, warm_reboot_execute_fake.arg1_val);
    TEST_ASSERT_EQUAL_HEX32(0u, warm_reboot_execute_fake.arg2_val);
    TEST_ASSERT_FALSE(warm_reboot_execute_fake.arg3_val);
}

static void test_ota_commit_idempotent_success_and_error(void) {
    /* Idempotent when not pending */
    warm_reboot_tbyb_is_pending_fake.return_val = false;
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_commit());
    TEST_ASSERT_EQUAL_UINT(0u, flash_explicit_buy_safe_fake.call_count);

    /* Pending + buy fails -> IO_ERROR, not marked committed */
    warm_reboot_tbyb_is_pending_fake.return_val = true;
    flash_explicit_buy_safe_fake.return_val = -1;
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_IO_ERROR, ota_handle_commit());
    TEST_ASSERT_EQUAL_UINT(1u, flash_explicit_buy_safe_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0u, warm_reboot_tbyb_mark_committed_fake.call_count);

    /* Pending + buy succeeds -> committed */
    flash_explicit_buy_safe_fake.return_val = 0;
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_commit());
    TEST_ASSERT_EQUAL_UINT(2u, flash_explicit_buy_safe_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1u, warm_reboot_tbyb_mark_committed_fake.call_count);
}

static void test_ota_abort_and_inactivity_timeout(void) {
    uint8_t sha[OTA_SHA256_DIGEST_SIZE] = {0x42};
    mock_pico_set_time_us(1000000ULL);

    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, 4096u, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_begin());
    TEST_ASSERT_TRUE(ota_is_active());

    test_upload_len = 123u;
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_abort());
    TEST_ASSERT_FALSE(ota_is_active());
    TEST_ASSERT_EQUAL_UINT(0u, test_upload_len);

    /* 60 s inactivity auto-abort */
    stage_begin_frame(FIRMWARE_ID, OTA_FLAG_REQUIRE_TBYB, 4096u, sha, false);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, ota_handle_begin());
    mock_pico_advance_time_us(OTA_INACTIVITY_TIMEOUT_US - 100000ULL);
    ota_process_task();
    TEST_ASSERT_TRUE(ota_is_active());

    mock_pico_advance_time_us(100000ULL);
    ota_process_task();
    TEST_ASSERT_FALSE(ota_is_active());
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_ota_info_stages_framed_json_for_all_boot_states);
    RUN_TEST(test_ota_begin_validation);
    RUN_TEST(test_ota_write_page_multipage_padding_retry_and_errors);
    RUN_TEST(test_ota_verify_checks_bitmap_sha_vectors_imagedef_and_tbyb);
    RUN_TEST(test_ota_apply_flushes_acks_and_calls_warm_reboot);
    RUN_TEST(test_ota_commit_idempotent_success_and_error);
    RUN_TEST(test_ota_abort_and_inactivity_timeout);
    return UNITY_END();
}
