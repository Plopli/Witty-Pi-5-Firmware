#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "i2c.h"
#include "wp5_i2c_slave.h"
#include "adc.h"
#include "conf.h"
#include "power.h"
#include "rtc.h"
#include "flash.h"
#include "fatfs_disk.h"
#include "id_eeprom.h"
#include "script.h"
#include "file_admin.h"
#include "usb_msc_device.h"
#include "main.h"
#include "product.h"
#include "log.h"
#include "ff.h"

DEFINE_FFF_GLOBALS;

extern bool apply_schedule_script(int dir, char *filename);

#define TEST_ADMIN_RPI_POWERING_OFF 2u
#define TEST_ADMIN_RPI_REBOOTING    3u

/* --- Global state expected by src/i2c.c --- */
uint8_t current_rpi_state = STATE_OFF;
uint8_t heartbeat_missing_count = 0;

static i2c_slave_handler_t captured_slave_handler = NULL;

static void capture_wp5_i2c_slave_init(i2c_inst_t *i2c, uint8_t address, i2c_slave_handler_t handler) {
    (void)i2c;
    (void)address;
    captured_slave_handler = handler;
}

FAKE_VOID_FUNC(wp5_i2c_slave_init, i2c_inst_t *, uint8_t, i2c_slave_handler_t);
FAKE_VOID_FUNC(wp5_i2c_slave_deinit, i2c_inst_t *);

FAKE_VALUE_FUNC(bool, read_voltage_mv, uint8_t, uint8_t *, uint8_t *);
FAKE_VALUE_FUNC(bool, read_current_ma, uint8_t, uint8_t *, uint8_t *);

FAKE_VALUE_FUNC(bool, is_log_saving_to_file);
FAKE_VOID_FUNC(save_logs_to_file);

FAKE_VOID_FUNC(flash_fatfs_init);
FAKE_VALUE_FUNC(bool, unmount_fatfs);
FAKE_VALUE_FUNC(bool, mount_fatfs);
FAKE_VOID_FUNC(create_default_dirs);
FAKE_VALUE_FUNC(bool, file_exists, const char *);
FAKE_VALUE_FUNC(bool, file_delete, const char *);
FAKE_VALUE_FUNC(bool, file_copy, const char *, const char *);
FAKE_VALUE_FUNC(bool, file_admin_download_is_active);
FAKE_VALUE_FUNC(bool, file_admin_download_is_quiet);

FAKE_VALUE_FUNC(bool, conf_set, const char *, uint8_t);
FAKE_VOID_FUNC(conf_reset);
FAKE_VOID_FUNC(conf_sync);

FAKE_VALUE_FUNC(bool, rtc_set_timestamp, int64_t);
FAKE_VOID_FUNC(rtc_sync_powman_timer);
FAKE_VOID_FUNC(rtc_schedule_powman_sync);
FAKE_VALUE_FUNC(int, i2c_write_timeout_us, i2c_inst_t *, uint8_t, const uint8_t *, size_t, bool, uint);
FAKE_VALUE_FUNC(int, i2c_read_timeout_us, i2c_inst_t *, uint8_t, uint8_t *, size_t, bool, uint);

static int default_i2c_write_ok(i2c_inst_t *i2c, uint8_t addr, const uint8_t *src, size_t len, bool nostop, uint timeout_us) {
    (void)i2c; (void)addr; (void)src; (void)nostop;
    TEST_ASSERT_EQUAL_UINT(I2C_MASTER_TIMEOUT_US, timeout_us);
    return (int)len;
}

static uint8_t fake_i2c0_rx_bytes[4];
static int default_i2c_read_ok(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len, bool nostop, uint timeout_us) {
    (void)i2c; (void)addr; (void)nostop;
    TEST_ASSERT_EQUAL_UINT(I2C_MASTER_TIMEOUT_US, timeout_us);
    if (dst && len > 0) {
        for (size_t i = 0; i < len; i++) {
            dst[i] = (i < sizeof(fake_i2c0_rx_bytes)) ? fake_i2c0_rx_bytes[i] : 0;
        }
    }
    return (int)len;
}

FAKE_VALUE_FUNC(uint8_t, get_power_mode);
FAKE_VALUE_FUNC(uint8_t, get_action_reason);
FAKE_VALUE_FUNC(bool, power_get_cached_rpi_3v3_present);
FAKE_VALUE_FUNC(bool, power_was_hw_watchdog_reboot);
FAKE_VALUE_FUNC(bool, power_is_vin_recoverable);
FAKE_VALUE_FUNC(uint8_t, power_get_failover_count);
FAKE_VALUE_FUNC(uint8_t, power_get_watchdog_reset_count);
FAKE_VALUE_FUNC(bool, is_usb_msc_device_mounted);
FAKE_VOID_FUNC(reset_heatbeat_checking_timer);
FAKE_VOID_FUNC(clear_system_up_timer);
FAKE_VALUE_FUNC(bool, request_shutdown, bool, uint8_t);

FAKE_VOID_FUNC(id_eeprom_write_protection, bool);

FAKE_VALUE_FUNC(bool, load_script, bool);
FAKE_VOID_FUNC(purge_script);
FAKE_VALUE_FUNC(bool, is_script_in_use);

FAKE_VOID_FUNC(file_admin_clear_download_state);
FAKE_VALUE_FUNC(uint8_t, file_admin_upload, uint8_t);
FAKE_VALUE_FUNC(uint8_t, file_admin_download, uint8_t);
FAKE_VALUE_FUNC(uint8_t, file_admin_delete, uint8_t);
FAKE_VALUE_FUNC(uint8_t, file_admin_load_chunk);
FAKE_VALUE_FUNC(uint8_t, file_admin_log_ram_snapshot);
FAKE_VALUE_FUNC(uint8_t, file_admin_log_tail);
FAKE_VALUE_FUNC(uint8_t, file_admin_log_truncate);
FAKE_VALUE_FUNC(uint8_t, file_admin_download_resend);
FAKE_VALUE_FUNC(bool, ota_is_active);
FAKE_VALUE_FUNC(uint8_t, ota_handle_info);
FAKE_VALUE_FUNC(uint8_t, ota_handle_begin);
FAKE_VALUE_FUNC(uint8_t, ota_handle_write_page);
FAKE_VALUE_FUNC(uint8_t, ota_handle_verify);
FAKE_VALUE_FUNC(uint8_t, ota_handle_apply);
FAKE_VALUE_FUNC(uint8_t, ota_handle_commit);
FAKE_VALUE_FUNC(uint8_t, ota_handle_abort);

FAKE_VALUE_FUNC(FRESULT, f_opendir, DIR *, const char *);
FAKE_VALUE_FUNC(FRESULT, f_readdir, DIR *, FILINFO *);
FAKE_VALUE_FUNC(FRESULT, f_closedir, DIR *);

uint8_t conf_get(const char *key) {
    if (strcmp(key, CONF_ADDRESS) == 0) {
        return I2C_SLAVE_ADDR;
    }
    return 0;
}

static char last_debug_log[256];
static unsigned int debug_log_calls = 0;

void debug_log(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(last_debug_log, sizeof(last_debug_log), fmt, args);
    va_end(args);
    debug_log_calls++;
}

static void simulate_i2c_write_reg(uint8_t reg, uint8_t val) {
    mock_pico_i2c_push_rx_byte(reg);
    mock_pico_i2c_push_rx_byte(val);

    mock_pico_set_in_isr(true);
    captured_slave_handler(i2c1, I2C_SLAVE_RECEIVE);
    captured_slave_handler(i2c1, I2C_SLAVE_RECEIVE);
    captured_slave_handler(i2c1, I2C_SLAVE_FINISH);
    mock_pico_set_in_isr(false);
}

static uint8_t simulate_i2c_read_reg(uint8_t reg) {
    mock_pico_i2c_push_rx_byte(reg);

    mock_pico_set_in_isr(true);
    captured_slave_handler(i2c1, I2C_SLAVE_RECEIVE);
    captured_slave_handler(i2c1, I2C_SLAVE_REQUEST);
    captured_slave_handler(i2c1, I2C_SLAVE_FINISH);
    mock_pico_set_in_isr(false);

    TEST_ASSERT_EQUAL_UINT(1, mock_pico_i2c_tx_count());
    return mock_pico_i2c_pop_tx_byte();
}

static bool request_shutdown_in_thread_with_i2c_pause(bool restart, uint8_t reason) {
    (void)restart;
    (void)reason;
    TEST_ASSERT_FALSE(mock_pico_is_in_isr());
    TEST_ASSERT_TRUE(i2c_external_slave_pause());
    return true;
}

void setUp(void) {
    mock_pico_reset();
    captured_slave_handler = NULL;
    last_debug_log[0] = '\0';
    debug_log_calls = 0;

    RESET_FAKE(wp5_i2c_slave_init);
    RESET_FAKE(wp5_i2c_slave_deinit);
    RESET_FAKE(read_voltage_mv);
    RESET_FAKE(read_current_ma);
    RESET_FAKE(is_log_saving_to_file);
    RESET_FAKE(save_logs_to_file);
    RESET_FAKE(flash_fatfs_init);
    RESET_FAKE(unmount_fatfs);
    RESET_FAKE(mount_fatfs);
    RESET_FAKE(file_admin_download_is_active);
    RESET_FAKE(file_admin_download_is_quiet);
    RESET_FAKE(create_default_dirs);
    RESET_FAKE(file_exists);
    RESET_FAKE(file_delete);
    RESET_FAKE(file_copy);
    RESET_FAKE(conf_set);
    RESET_FAKE(conf_reset);
    RESET_FAKE(conf_sync);
    RESET_FAKE(rtc_set_timestamp);
    RESET_FAKE(rtc_sync_powman_timer);
    RESET_FAKE(rtc_schedule_powman_sync);
    RESET_FAKE(i2c_write_timeout_us);
    RESET_FAKE(i2c_read_timeout_us);
    RESET_FAKE(get_power_mode);
    RESET_FAKE(get_action_reason);
    RESET_FAKE(power_get_cached_rpi_3v3_present);
    RESET_FAKE(power_was_hw_watchdog_reboot);
    RESET_FAKE(power_is_vin_recoverable);
    RESET_FAKE(power_get_failover_count);
    RESET_FAKE(power_get_watchdog_reset_count);
    RESET_FAKE(is_usb_msc_device_mounted);
    RESET_FAKE(reset_heatbeat_checking_timer);
    RESET_FAKE(clear_system_up_timer);
    RESET_FAKE(request_shutdown);
    RESET_FAKE(id_eeprom_write_protection);
    RESET_FAKE(load_script);
    RESET_FAKE(purge_script);
    RESET_FAKE(is_script_in_use);
    RESET_FAKE(file_admin_clear_download_state);
    RESET_FAKE(file_admin_upload);
    RESET_FAKE(file_admin_download);
    RESET_FAKE(file_admin_delete);
    RESET_FAKE(file_admin_load_chunk);
    RESET_FAKE(ota_is_active);
    RESET_FAKE(ota_handle_info);
    RESET_FAKE(ota_handle_begin);
    RESET_FAKE(ota_handle_write_page);
    RESET_FAKE(ota_handle_verify);
    RESET_FAKE(ota_handle_apply);
    RESET_FAKE(ota_handle_commit);
    RESET_FAKE(ota_handle_abort);
    RESET_FAKE(f_opendir);
    RESET_FAKE(f_readdir);
    RESET_FAKE(f_closedir);
    FFF_RESET_HISTORY();

    request_shutdown_fake.return_val = true;
    i2c_write_timeout_us_fake.custom_fake = default_i2c_write_ok;
    i2c_read_timeout_us_fake.custom_fake = default_i2c_read_ok;
    memset(fake_i2c0_rx_bytes, 0, sizeof(fake_i2c0_rx_bytes));
    wp5_i2c_slave_init_fake.custom_fake = capture_wp5_i2c_slave_init;
    i2c_devices_init();
    TEST_ASSERT_NOT_NULL(captured_slave_handler);
}

void tearDown(void) {
}

static void test_i2c_slave_request_in_isr_uses_busy_wait_not_sleep(void) {
    uint8_t fw_id = simulate_i2c_read_reg(I2C_FW_ID);

    TEST_ASSERT_EQUAL_UINT32(0, mock_pico_get_sleep_in_isr_count());
    TEST_ASSERT_EQUAL_UINT64(7, mock_pico_get_busy_wait_us_total());
    TEST_ASSERT_EQUAL_HEX8(FIRMWARE_ID, fw_id);
}

static void test_i2c_admin_shutdown_poweroff_is_deferred_out_of_isr(void) {
    request_shutdown_fake.custom_fake = request_shutdown_in_thread_with_i2c_pause;

    simulate_i2c_write_reg(I2C_ADMIN_SHUTDOWN, TEST_ADMIN_RPI_POWERING_OFF);

    TEST_ASSERT_EQUAL_UINT(0, request_shutdown_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, wp5_i2c_slave_deinit_fake.call_count);

    i2c_process_pending_admin_command();

    TEST_ASSERT_EQUAL_UINT(1, request_shutdown_fake.call_count);
    TEST_ASSERT_FALSE(request_shutdown_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT8(ACTION_REASON_EXTERNAL_SHUTDOWN, request_shutdown_fake.arg1_val);
    TEST_ASSERT_EQUAL_UINT(1, wp5_i2c_slave_deinit_fake.call_count);

    /* Consumed once; second main-loop poll must not re-fire. */
    i2c_process_pending_admin_command();
    TEST_ASSERT_EQUAL_UINT(1, request_shutdown_fake.call_count);
}

static void test_i2c_admin_shutdown_reboot_is_deferred_out_of_isr(void) {
    request_shutdown_fake.custom_fake = request_shutdown_in_thread_with_i2c_pause;

    simulate_i2c_write_reg(I2C_ADMIN_SHUTDOWN, TEST_ADMIN_RPI_REBOOTING);

    TEST_ASSERT_EQUAL_UINT(0, request_shutdown_fake.call_count);

    i2c_process_pending_admin_command();

    TEST_ASSERT_EQUAL_UINT(1, request_shutdown_fake.call_count);
    TEST_ASSERT_TRUE(request_shutdown_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT8(ACTION_REASON_EXTERNAL_REBOOT, request_shutdown_fake.arg1_val);
    TEST_ASSERT_EQUAL_UINT(1, wp5_i2c_slave_deinit_fake.call_count);
}

static void test_i2c_admin_shutdown_ignores_invalid_values(void) {
    simulate_i2c_write_reg(I2C_ADMIN_SHUTDOWN, 0);
    simulate_i2c_write_reg(I2C_ADMIN_SHUTDOWN, 1);
    simulate_i2c_write_reg(I2C_ADMIN_SHUTDOWN, 0xFF);

    i2c_process_pending_admin_command();

    TEST_ASSERT_EQUAL_UINT(0, request_shutdown_fake.call_count);
}

static void test_i2c_admin_shutdown_latest_request_wins_before_drain(void) {
    simulate_i2c_write_reg(I2C_ADMIN_SHUTDOWN, TEST_ADMIN_RPI_POWERING_OFF);
    simulate_i2c_write_reg(I2C_ADMIN_SHUTDOWN, TEST_ADMIN_RPI_REBOOTING);

    i2c_process_pending_admin_command();

    TEST_ASSERT_EQUAL_UINT(1, request_shutdown_fake.call_count);
    TEST_ASSERT_TRUE(request_shutdown_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT8(ACTION_REASON_EXTERNAL_REBOOT, request_shutdown_fake.arg1_val);
}

static void test_i2c_admin_shutdown_and_admin_command_both_process(void) {
    simulate_i2c_write_reg(I2C_ADMIN_SHUTDOWN, TEST_ADMIN_RPI_POWERING_OFF);
    simulate_i2c_write_reg(I2C_ADMIN_PASSWORD, (I2C_ADMIN_PWD_CMD_PRINT_PRODUCT_INFO >> 8) & 0xFF);
    simulate_i2c_write_reg(I2C_ADMIN_COMMAND, I2C_ADMIN_PWD_CMD_PRINT_PRODUCT_INFO & 0xFF);

    i2c_process_pending_admin_command();

    TEST_ASSERT_EQUAL_UINT(1, request_shutdown_fake.call_count);
    TEST_ASSERT_FALSE(request_shutdown_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT8(ACTION_REASON_EXTERNAL_SHUTDOWN, request_shutdown_fake.arg1_val);
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, simulate_i2c_read_reg(I2C_ADMIN_CONTEXT));
}

static size_t build_filename_packet(uint8_t *buf, size_t buf_size, const char *filename) {
    size_t name_len = strlen(filename);
    size_t needed = 1 + name_len + 1 + 2 + 1; /* <filename|HH> */
    TEST_ASSERT_TRUE(needed <= buf_size);

    buf[0] = '<';
    memcpy(&buf[1], filename, name_len);
    buf[1 + name_len] = '|';

    uint8_t crc = i2c_calculate_crc8(buf, 1 + name_len + 1);
    char hex[3];
    snprintf(hex, sizeof(hex), "%02X", crc);
    buf[2 + name_len] = (uint8_t)hex[0];
    buf[3 + name_len] = (uint8_t)hex[1];
    buf[4 + name_len] = '>';
    return needed;
}

static void test_unpack_filename_valid_packet(void) {
    uint8_t pkt[64];
    size_t len = build_filename_packet(pkt, sizeof(pkt), "test.wpi");
    char out[ADMIN_MAX_FILENAME_LEN] = {0};

    TEST_ASSERT_TRUE(i2c_unpack_filename(pkt, len, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("test.wpi", out);
}

static void test_unpack_filename_exact_max_len_succeeds(void) {
    char max_name[ADMIN_MAX_FILENAME_LEN];
    memset(max_name, 'a', ADMIN_MAX_FILENAME_LEN - 5);
    memcpy(max_name + ADMIN_MAX_FILENAME_LEN - 5, ".wpi", 5); /* 47 chars + '\0' */

    uint8_t pkt[128];
    size_t len = build_filename_packet(pkt, sizeof(pkt), max_name);
    char *out = malloc(ADMIN_MAX_FILENAME_LEN);
    TEST_ASSERT_NOT_NULL(out);

    TEST_ASSERT_TRUE(i2c_unpack_filename(pkt, len, out, ADMIN_MAX_FILENAME_LEN));
    TEST_ASSERT_EQUAL_STRING(max_name, out);
    free(out);
}

static void test_unpack_filename_oversized_rejected_without_overflow(void) {
    char long_name[65];
    memset(long_name, 'b', 60);
    memcpy(long_name + 60, ".wpi", 5); /* 64 chars */

    uint8_t pkt[128];
    size_t len = build_filename_packet(pkt, sizeof(pkt), long_name);

    /* Exact output_size boundary: 48-char name in 48-byte buffer (needs 49 for NUL) */
    char exact_over_name[49];
    memset(exact_over_name, 'c', 44);
    memcpy(exact_over_name + 44, ".wpi", 5); /* 48 chars */
    uint8_t pkt48[128];
    size_t len48 = build_filename_packet(pkt48, sizeof(pkt48), exact_over_name);

    char *out = malloc(ADMIN_MAX_FILENAME_LEN);
    TEST_ASSERT_NOT_NULL(out);
    memset(out, 0x5A, ADMIN_MAX_FILENAME_LEN);

    TEST_ASSERT_FALSE(i2c_unpack_filename(pkt48, len48, out, ADMIN_MAX_FILENAME_LEN));
    TEST_ASSERT_FALSE(i2c_unpack_filename(pkt, len, out, ADMIN_MAX_FILENAME_LEN));
    free(out);
}

static void test_unpack_filename_non_nul_terminated_heap_input(void) {
    /* Valid packet in exact-sized heap buffer without trailing NUL */
    uint8_t tmp[64];
    size_t len = build_filename_packet(tmp, sizeof(tmp), "abc.wpi");
    uint8_t *heap_pkt = malloc(len);
    TEST_ASSERT_NOT_NULL(heap_pkt);
    memcpy(heap_pkt, tmp, len);

    char out[ADMIN_MAX_FILENAME_LEN];
    TEST_ASSERT_TRUE(i2c_unpack_filename(heap_pkt, len, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("abc.wpi", out);
    free(heap_pkt);

    /* Packet missing '>' in exact-sized heap buffer without trailing NUL (e.g. full 4096 buffer) */
    uint8_t *unterminated = malloc(4096);
    TEST_ASSERT_NOT_NULL(unterminated);
    memset(unterminated, 'x', 4096);
    unterminated[0] = '<';
    unterminated[10] = '|';
    TEST_ASSERT_FALSE(i2c_unpack_filename(unterminated, 4096, out, sizeof(out)));
    free(unterminated);
}

static void test_unpack_filename_rejects_embedded_nul(void) {
    uint8_t pkt[32];
    pkt[0] = '<';
    pkt[1] = 'a';
    pkt[2] = '\0';
    pkt[3] = 'b';
    pkt[4] = '|';
    uint8_t crc = i2c_calculate_crc8(pkt, 5);
    char hex[3];
    snprintf(hex, sizeof(hex), "%02X", crc);
    pkt[5] = (uint8_t)hex[0];
    pkt[6] = (uint8_t)hex[1];
    pkt[7] = '>';

    char out[ADMIN_MAX_FILENAME_LEN];
    TEST_ASSERT_FALSE(i2c_unpack_filename(pkt, 8, out, sizeof(out)));
}

static void test_unpack_filename_overlapping_inplace_succeeds(void) {
    uint8_t buf[64];
    size_t len = build_filename_packet(buf, sizeof(buf), "sched.wpi");

    TEST_ASSERT_TRUE(i2c_unpack_filename(buf, len, (char *)buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("sched.wpi", (const char *)buf);
}

static bool fake_file_exists_true(const char *path) {
    (void)path;
    return true;
}

static void test_apply_schedule_script_rejects_path_traversal(void) {
    file_exists_fake.custom_fake = fake_file_exists_true;

    TEST_ASSERT_FALSE(apply_schedule_script(4, "../conf/WittyPi5.conf"));
    TEST_ASSERT_FALSE(apply_schedule_script(4, "sub\\bad.wpi"));
    TEST_ASSERT_EQUAL_UINT(0, file_exists_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, file_copy_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, file_delete_fake.call_count);
}

static void test_apply_schedule_script_in_place_does_not_delete_source_wpi(void) {
    file_exists_fake.custom_fake = fake_file_exists_true;
    file_delete_fake.return_val = true;
    load_script_fake.return_val = true;

    TEST_ASSERT_TRUE(apply_schedule_script(4, "schedule.wpi"));
    TEST_ASSERT_EQUAL_UINT(0, file_copy_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, purge_script_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(2, file_delete_fake.call_count);
    TEST_ASSERT_EQUAL_STRING(ACT_SCRIPT_PATH, file_delete_fake.arg0_history[0]);
    TEST_ASSERT_EQUAL_STRING(SKD_SCRIPT_PATH, file_delete_fake.arg0_history[1]);
    TEST_ASSERT_EQUAL_UINT(1, load_script_fake.call_count);
}

static void test_apply_schedule_script_copy_failure_preserves_existing_schedule(void) {
    file_exists_fake.custom_fake = fake_file_exists_true;
    file_copy_fake.return_val = false;

    TEST_ASSERT_FALSE(apply_schedule_script(4, "other.wpi"));
    TEST_ASSERT_EQUAL_UINT(1, file_copy_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, file_delete_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, purge_script_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, load_script_fake.call_count);
}

static void test_i2c_finish_resets_index_so_single_byte_probe_cannot_desync_writes(void) {
    /* 1-byte write probe sets register index and issues STOP (I2C_SLAVE_FINISH) without data */
    mock_pico_i2c_push_rx_byte(I2C_CONF_DEFAULT_ON_DELAY);
    mock_pico_set_in_isr(true);
    captured_slave_handler(i2c1, I2C_SLAVE_RECEIVE);
    captured_slave_handler(i2c1, I2C_SLAVE_FINISH);
    mock_pico_set_in_isr(false);

    /* Subsequent 2-byte write targets I2C_CONF_POWER_CUT_DELAY with value 0x1E (30) */
    simulate_i2c_write_reg(I2C_CONF_POWER_CUT_DELAY, 0x1E);

    TEST_ASSERT_EQUAL_UINT(1, conf_set_fake.call_count);
    TEST_ASSERT_EQUAL_STRING(CONF_POWER_CUT_DELAY, conf_set_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT8(0x1E, conf_set_fake.arg1_val);
}

static void test_i2c_repeated_start_read_after_finish_uses_cached_index(void) {
    /* Master writes register address + STOP/RESTART, then reads without rewriting index */
    mock_pico_i2c_push_rx_byte(I2C_FW_ID);
    mock_pico_set_in_isr(true);
    captured_slave_handler(i2c1, I2C_SLAVE_RECEIVE);
    captured_slave_handler(i2c1, I2C_SLAVE_FINISH);
    captured_slave_handler(i2c1, I2C_SLAVE_REQUEST);
    captured_slave_handler(i2c1, I2C_SLAVE_FINISH);
    mock_pico_set_in_isr(false);

    TEST_ASSERT_EQUAL_UINT(1, mock_pico_i2c_tx_count());
    TEST_ASSERT_EQUAL_HEX8(FIRMWARE_ID, mock_pico_i2c_pop_tx_byte());
}

static void test_admin_dir_and_upload_ignored_while_command_pending(void) {
    /* Prepare upload packet and set directory to 4 */
    simulate_i2c_write_reg(I2C_ADMIN_DIR, 4);
    uint8_t pkt[32];
    size_t len = build_filename_packet(pkt, sizeof(pkt), "a.wpi");
    for (size_t i = 0; i < len; i++) {
        simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, pkt[i]);
    }
    TEST_ASSERT_EQUAL_UINT(len, i2c_get_upload_buffer_len());

    /* Queue deferred admin command -> admin_cmd_pending == true */
    simulate_i2c_write_reg(I2C_ADMIN_PASSWORD, (I2C_ADMIN_PWD_CMD_CHOOSE_SCRIPT >> 8) & 0xFF);
    simulate_i2c_write_reg(I2C_ADMIN_COMMAND, I2C_ADMIN_PWD_CMD_CHOOSE_SCRIPT & 0xFF);

    /* Attempt to overwrite DIR and UPLOAD while command is still pending */
    simulate_i2c_write_reg(I2C_ADMIN_DIR, 2);
    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, '<');
    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, 'X');

    TEST_ASSERT_EQUAL_UINT8(4, simulate_i2c_read_reg(I2C_ADMIN_DIR));
    TEST_ASSERT_EQUAL_UINT(len, i2c_get_upload_buffer_len());
    TEST_ASSERT_EQUAL_MEMORY(pkt, i2c_get_upload_buffer(), len);

    /* Drain pending command */
    file_exists_fake.return_val = false;
    i2c_process_pending_admin_command();

    /* Now DIR and UPLOAD accept new writes again */
    simulate_i2c_write_reg(I2C_ADMIN_DIR, 2);
    TEST_ASSERT_EQUAL_UINT8(2, simulate_i2c_read_reg(I2C_ADMIN_DIR));
}

static void test_i2c_quiet_timing_is_monotonic_across_powman_dst_rollback(void) {
    TEST_ASSERT_TRUE(i2c_external_slave_is_quiet(10));

    mock_pico_set_time_us(10000000ULL); /* 10s monotonic */
    mock_pico_set_powman_ms(10000000ULL);
    (void)simulate_i2c_read_reg(I2C_FW_ID);

    TEST_ASSERT_FALSE(i2c_external_slave_is_quiet(50));

    /* Simulate 1-hour autumn DST rollback in POWMAN wall clock without advancing boot time */
    mock_pico_set_powman_ms(10000000ULL - 3600000ULL);
    TEST_ASSERT_FALSE(i2c_external_slave_is_quiet(50));

    /* Advancing monotonic boot time by 60ms marks bus quiet */
    mock_pico_advance_time_us(60000ULL);
    TEST_ASSERT_TRUE(i2c_external_slave_is_quiet(50));
}

static void test_heartbeat_throttle_is_monotonic_across_powman_dst_rollback(void) {
    mock_pico_set_time_us(100000ULL); /* 100ms after boot */
    mock_pico_set_powman_ms(5000000ULL);

    (void)simulate_i2c_read_reg(I2C_ADMIN_SHUTDOWN);
    TEST_ASSERT_EQUAL_UINT(1, reset_heatbeat_checking_timer_fake.call_count);

    /* Within 500ms monotonic window, even if POWMAN rolls backwards by 1h, must be throttled */
    mock_pico_set_powman_ms(5000000ULL - 3600000ULL);
    mock_pico_advance_time_us(200000ULL); /* +200ms */
    (void)simulate_i2c_read_reg(I2C_ADMIN_SHUTDOWN);
    TEST_ASSERT_EQUAL_UINT(1, reset_heatbeat_checking_timer_fake.call_count);

    /* Past 500ms monotonic window -> second heartbeat accepted */
    mock_pico_advance_time_us(400000ULL); /* +400ms (total +600ms) */
    (void)simulate_i2c_read_reg(I2C_ADMIN_SHUTDOWN);
    TEST_ASSERT_EQUAL_UINT(2, reset_heatbeat_checking_timer_fake.call_count);
}

static void test_i2c_admin_print_product_info_includes_plopli_suffix(void) {
    simulate_i2c_write_reg(I2C_ADMIN_PASSWORD, (I2C_ADMIN_PWD_CMD_PRINT_PRODUCT_INFO >> 8) & 0xFF);
    simulate_i2c_write_reg(I2C_ADMIN_COMMAND, I2C_ADMIN_PWD_CMD_PRINT_PRODUCT_INFO & 0xFF);

    i2c_process_pending_admin_command();

    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, simulate_i2c_read_reg(I2C_ADMIN_CONTEXT));
    TEST_ASSERT_NOT_NULL(strstr(last_debug_log, "(Firmware: V1.8-plopli)"));
    TEST_ASSERT_EQUAL_UINT8(1, simulate_i2c_read_reg(I2C_FW_VERSION_MAJOR));
    TEST_ASSERT_EQUAL_UINT8(8, simulate_i2c_read_reg(I2C_FW_VERSION_MINOR));
}

static void test_upload_frame_active_tracks_begin_end_and_dir_change(void) {
    TEST_ASSERT_FALSE(i2c_is_upload_active());

    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, PACKET_BEGIN);
    TEST_ASSERT_TRUE(i2c_is_upload_active());

    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, 'a');
    TEST_ASSERT_TRUE(i2c_is_upload_active());

    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, PACKET_END);
    TEST_ASSERT_FALSE(i2c_is_upload_active());

    /* Changing I2C_ADMIN_DIR aborts an open upload frame */
    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, PACKET_BEGIN);
    TEST_ASSERT_TRUE(i2c_is_upload_active());

    simulate_i2c_write_reg(I2C_ADMIN_DIR, DIRECTORY_SCHEDULE);
    TEST_ASSERT_FALSE(i2c_is_upload_active());
}

static void test_upload_frame_active_refreshes_and_expires_after_timeout(void) {
    mock_pico_set_time_us(1000000ULL);
    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, PACKET_BEGIN);
    TEST_ASSERT_TRUE(i2c_is_upload_active());

    /* Advancing 4s and receiving a byte refreshes the 5s window */
    mock_pico_advance_time_us(4000000ULL);
    TEST_ASSERT_TRUE(i2c_is_upload_active());
    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, 'x');

    mock_pico_advance_time_us(4000000ULL);
    TEST_ASSERT_TRUE(i2c_is_upload_active());

    /* Advancing another 1s reaches 5s since last byte -> expires */
    mock_pico_advance_time_us(1000000ULL);
    TEST_ASSERT_FALSE(i2c_is_upload_active());
}

static void test_upload_frame_active_clears_on_buffer_overflow(void) {
    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, PACKET_BEGIN);
    TEST_ASSERT_TRUE(i2c_is_upload_active());

    for (size_t i = 0; i < I2C_UPLOAD_BUFFER_SIZE; i++) {
        simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, 'Z');
    }

    TEST_ASSERT_TRUE(i2c_is_upload_buffer_overflowed());
    TEST_ASSERT_FALSE(i2c_is_upload_active());
}

static void test_rx8025_time_writes_schedule_coalesced_sync_not_sync_in_isr(void) {
    for (uint8_t reg = I2C_VREG_RX8025_SEC; reg <= I2C_VREG_RX8025_YEAR; reg++) {
        simulate_i2c_write_reg(reg, 0x01);
    }

    TEST_ASSERT_EQUAL_UINT(0, rtc_sync_powman_timer_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(7, rtc_schedule_powman_sync_fake.call_count);
}

static void test_i2c0_timeout_preserves_cached_tmp112_and_aborts_rmw(void) {
    /* Seed cached TEMP MSB/LSB with a valid read */
    fake_i2c0_rx_bytes[0] = 0x19;
    fake_i2c0_rx_bytes[1] = 0x80;
    TEST_ASSERT_EQUAL_HEX8(0x19, get_virtual_register(I2C_VREG_TMP112_TEMP_MSB));
    TEST_ASSERT_EQUAL_HEX8(0x80, get_virtual_register(I2C_VREG_TMP112_TEMP_LSB));

    /* Timeout on read must return 0x00 and NOT overwrite cached LSB */
    i2c_read_timeout_us_fake.custom_fake = NULL;
    i2c_read_timeout_us_fake.return_val = PICO_ERROR_TIMEOUT;
    TEST_ASSERT_EQUAL_HEX8(0x00, get_virtual_register(I2C_VREG_TMP112_TEMP_MSB));
    TEST_ASSERT_EQUAL_HEX8(0x80, get_virtual_register(I2C_VREG_TMP112_TEMP_LSB));

    /* Timeout on read during TMP112 RMW write must abort without issuing write */
    RESET_FAKE(i2c_write_timeout_us);
    i2c_write_timeout_us_fake.custom_fake = default_i2c_write_ok;
    TEST_ASSERT_EQUAL_INT8(PICO_ERROR_TIMEOUT, set_virtual_register(I2C_VREG_TMP112_TLOW_MSB, 0x20));
    TEST_ASSERT_EQUAL_UINT(1, i2c_write_timeout_us_fake.call_count); /* reg select only; no 3-byte write */

    /* Timeout on write must propagate PICO_ERROR_TIMEOUT */
    i2c_write_timeout_us_fake.custom_fake = NULL;
    i2c_write_timeout_us_fake.return_val = PICO_ERROR_TIMEOUT;
    TEST_ASSERT_EQUAL_INT(PICO_ERROR_TIMEOUT, i2c_write_to_slave(RX8025_ADDRESS, 0x00, fake_i2c0_rx_bytes, 1));
    TEST_ASSERT_EQUAL_INT(PICO_ERROR_TIMEOUT, i2c_read_from_slave(RX8025_ADDRESS, 0x00, fake_i2c0_rx_bytes, 1));
}

static void test_upload_coalesced_rx_fifo_writes_self_sync_without_injecting_0x43(void) {
    /* 1. Starting from i2c_index == -1: drain [0x43, '<', 0x43, 'A', 0x43, '>'] in one pass
     *    without intermediate I2C_SLAVE_FINISH events. Must append ONLY "<A>". */
    const uint8_t tx_seq1[] = {I2C_ADMIN_UPLOAD, '<', I2C_ADMIN_UPLOAD, 'A', I2C_ADMIN_UPLOAD, '>'};
    mock_pico_set_in_isr(true);
    for (size_t i = 0; i < sizeof(tx_seq1); i++) {
        mock_pico_i2c_push_rx_byte(tx_seq1[i]);
        captured_slave_handler(i2c1, I2C_SLAVE_RECEIVE);
    }
    captured_slave_handler(i2c1, I2C_SLAVE_FINISH);
    mock_pico_set_in_isr(false);

    TEST_ASSERT_FALSE(i2c_is_upload_active());
    TEST_ASSERT_EQUAL_UINT(3, i2c_get_upload_buffer_len());
    TEST_ASSERT_EQUAL_MEMORY("<A>", i2c_get_upload_buffer(), 3);

    /* 2. Starting from i2c_index == 0x43 (consumed in prior IRQ): drain ['<', 0x43, 'B']
     *    in one pass without intermediate I2C_SLAVE_FINISH. Must append ONLY "<B". */
    mock_pico_set_in_isr(true);
    mock_pico_i2c_push_rx_byte(I2C_ADMIN_UPLOAD);
    captured_slave_handler(i2c1, I2C_SLAVE_RECEIVE);
    mock_pico_set_in_isr(false);

    const uint8_t tx_seq2[] = {'<', I2C_ADMIN_UPLOAD, 'B'};
    mock_pico_set_in_isr(true);
    for (size_t i = 0; i < sizeof(tx_seq2); i++) {
        mock_pico_i2c_push_rx_byte(tx_seq2[i]);
        captured_slave_handler(i2c1, I2C_SLAVE_RECEIVE);
    }
    captured_slave_handler(i2c1, I2C_SLAVE_FINISH);
    mock_pico_set_in_isr(false);

    TEST_ASSERT_TRUE(i2c_is_upload_active());
    TEST_ASSERT_EQUAL_UINT(2, i2c_get_upload_buffer_len());
    TEST_ASSERT_EQUAL_MEMORY("<B", i2c_get_upload_buffer(), 2);

    /* 3. Immediately following write to another register targets that register cleanly */
    simulate_i2c_write_reg(I2C_ADMIN_DIR, DIRECTORY_SCHEDULE);
    TEST_ASSERT_EQUAL_UINT8(DIRECTORY_SCHEDULE, simulate_i2c_read_reg(I2C_ADMIN_DIR));
}

static void test_file_transfer_active_combines_upload_and_download(void) {
    file_admin_download_is_active_fake.return_val = false;
    TEST_ASSERT_FALSE(i2c_is_file_transfer_active());

    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, PACKET_BEGIN);
    TEST_ASSERT_TRUE(i2c_is_file_transfer_active());

    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, PACKET_END);
    TEST_ASSERT_FALSE(i2c_is_file_transfer_active());

    file_admin_download_is_active_fake.return_val = true;
    TEST_ASSERT_TRUE(i2c_is_file_transfer_active());
    file_admin_download_is_active_fake.return_val = false;
    TEST_ASSERT_FALSE(i2c_is_file_transfer_active());
}

static void test_ext_magic_and_caps_are_read_only(void) {
    TEST_ASSERT_EQUAL_HEX8(WP5_EXT_MAGIC, simulate_i2c_read_reg(I2C_EXT_MAGIC));
    simulate_i2c_write_reg(I2C_EXT_MAGIC, 0x42);
    TEST_ASSERT_EQUAL_HEX8(WP5_EXT_MAGIC, simulate_i2c_read_reg(I2C_EXT_MAGIC));

    TEST_ASSERT_EQUAL_HEX8(WP5_CAP_LOG_EXT | WP5_CAP_TRANSFER_EXT | WP5_CAP_TELEMETRY_EXT | WP5_CAP_OTA_EXT, simulate_i2c_read_reg(I2C_EXT_CAPS));
    simulate_i2c_write_reg(I2C_EXT_CAPS, 0xFF);
    TEST_ASSERT_EQUAL_HEX8(WP5_CAP_LOG_EXT | WP5_CAP_TRANSFER_EXT | WP5_CAP_TELEMETRY_EXT | WP5_CAP_OTA_EXT, simulate_i2c_read_reg(I2C_EXT_CAPS));

    for (uint8_t reg = I2C_EXT_STATUS_FLAGS; reg <= I2C_EXT_WATCHDOG_RESETS; reg++) {
        TEST_ASSERT_EQUAL_HEX8(0x00, simulate_i2c_read_reg(reg));
        simulate_i2c_write_reg(reg, 0xAB);
        TEST_ASSERT_EQUAL_HEX8(0x00, simulate_i2c_read_reg(reg));
    }

    TEST_ASSERT_EQUAL_UINT8(WP5_UPLOAD_BURST_MAX, simulate_i2c_read_reg(I2C_EXT_BURST_MAX));
    simulate_i2c_write_reg(I2C_EXT_BURST_MAX, 99);
    TEST_ASSERT_EQUAL_UINT8(WP5_UPLOAD_BURST_MAX, simulate_i2c_read_reg(I2C_EXT_BURST_MAX));
}

static void test_ext_param_rw_and_guarded_while_command_pending(void) {
    TEST_ASSERT_EQUAL_UINT8(0, simulate_i2c_read_reg(I2C_EXT_PARAM));
    TEST_ASSERT_EQUAL_UINT8(0, i2c_get_ext_param());

    simulate_i2c_write_reg(I2C_EXT_PARAM, 16);
    TEST_ASSERT_EQUAL_UINT8(16, simulate_i2c_read_reg(I2C_EXT_PARAM));
    TEST_ASSERT_EQUAL_UINT8(16, i2c_get_ext_param());

    /* Queue an admin command (stays pending until main loop runs) */
    simulate_i2c_write_reg(I2C_ADMIN_PASSWORD, (uint8_t)(I2C_ADMIN_PWD_CMD_PRINT_PRODUCT_INFO >> 8));
    simulate_i2c_write_reg(I2C_ADMIN_COMMAND, (uint8_t)(I2C_ADMIN_PWD_CMD_PRINT_PRODUCT_INFO & 0xFF));

    /* Mutation while pending must be ignored */
    simulate_i2c_write_reg(I2C_EXT_PARAM, 99);
    TEST_ASSERT_EQUAL_UINT8(16, simulate_i2c_read_reg(I2C_EXT_PARAM));
    TEST_ASSERT_EQUAL_UINT8(16, i2c_get_ext_param());

    /* Drain command and confirm writes resume */
    i2c_process_pending_admin_command();
    simulate_i2c_write_reg(I2C_EXT_PARAM, 32);
    TEST_ASSERT_EQUAL_UINT8(32, simulate_i2c_read_reg(I2C_EXT_PARAM));
    TEST_ASSERT_EQUAL_UINT8(32, i2c_get_ext_param());
}

static void test_log_ext_admin_commands_dispatch(void) {
    RESET_FAKE(file_admin_log_ram_snapshot);
    RESET_FAKE(file_admin_log_tail);
    RESET_FAKE(file_admin_log_truncate);
    file_admin_log_ram_snapshot_fake.return_val = ADMIN_STATUS_OK;
    file_admin_log_tail_fake.return_val = ADMIN_STATUS_OK;
    file_admin_log_truncate_fake.return_val = ADMIN_STATUS_OK;

    const uint16_t cmds[] = {
        I2C_ADMIN_PWD_CMD_LOG_RAM_SNAPSHOT,
        I2C_ADMIN_PWD_CMD_LOG_TAIL,
        I2C_ADMIN_PWD_CMD_LOG_TRUNCATE,
    };
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        simulate_i2c_write_reg(I2C_ADMIN_PASSWORD, (uint8_t)(cmds[i] >> 8));
        simulate_i2c_write_reg(I2C_ADMIN_COMMAND, (uint8_t)(cmds[i] & 0xFF));
        i2c_process_pending_admin_command();
        TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, simulate_i2c_read_reg(I2C_ADMIN_CONTEXT));
    }
    TEST_ASSERT_EQUAL_UINT(1, file_admin_log_ram_snapshot_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, file_admin_log_tail_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, file_admin_log_truncate_fake.call_count);

    RESET_FAKE(file_admin_download_resend);
    file_admin_download_resend_fake.return_val = ADMIN_STATUS_OK;
    simulate_i2c_write_reg(I2C_ADMIN_PASSWORD, (uint8_t)(I2C_ADMIN_PWD_CMD_DOWNLOAD_RESEND >> 8));
    simulate_i2c_write_reg(I2C_ADMIN_COMMAND, (uint8_t)(I2C_ADMIN_PWD_CMD_DOWNLOAD_RESEND & 0xFF));
    i2c_process_pending_admin_command();
    TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, simulate_i2c_read_reg(I2C_ADMIN_CONTEXT));
    TEST_ASSERT_EQUAL_UINT(1, file_admin_download_resend_fake.call_count);
}

static void push_i2c_burst_stream(const uint8_t *bytes, size_t len, bool send_finish) {
    mock_pico_set_in_isr(true);
    for (size_t i = 0; i < len; i++) {
        mock_pico_i2c_push_rx_byte(bytes[i]);
        captured_slave_handler(i2c1, I2C_SLAVE_RECEIVE);
    }
    if (send_finish) {
        captured_slave_handler(i2c1, I2C_SLAVE_FINISH);
    }
    mock_pico_set_in_isr(false);
}

static void test_burst_upload_self_syncs_and_rejects_invalid_lengths(void) {
    /* Valid single burst of 12 bytes */
    const uint8_t burst1[] = {I2C_ADMIN_UPLOAD_BURST, 12, '<','t','|','a','b','c','d','e','|','0','0','>'};
    push_i2c_burst_stream(burst1, sizeof(burst1), true);
    TEST_ASSERT_FALSE(i2c_is_upload_active());
    TEST_ASSERT_EQUAL_UINT(12, i2c_get_upload_buffer_len());
    TEST_ASSERT_EQUAL_MEMORY("<t|abcde|00>", i2c_get_upload_buffer(), 12);

    /* Coalesced back-to-back burst frames in a single RX FIFO drain (no STOP between) */
    const uint8_t burst_coal[] = {
        I2C_ADMIN_UPLOAD_BURST, 4, '<','a','b','c',
        I2C_ADMIN_UPLOAD_BURST, 3, 'd','e','>'
    };
    push_i2c_burst_stream(burst_coal, sizeof(burst_coal), true);
    TEST_ASSERT_FALSE(i2c_is_upload_active());
    TEST_ASSERT_EQUAL_UINT(7, i2c_get_upload_buffer_len());
    TEST_ASSERT_EQUAL_MEMORY("<abcde>", i2c_get_upload_buffer(), 7);

    /* Mix legacy 0x43 and burst 0x4F cleanly (while in /schedule) */
    simulate_i2c_write_reg(I2C_ADMIN_DIR, DIRECTORY_SCHEDULE);
    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, '<');
    TEST_ASSERT_TRUE(i2c_is_upload_active());
    const uint8_t burst_mid[] = {I2C_ADMIN_UPLOAD_BURST, 2, 'X','Y'};
    push_i2c_burst_stream(burst_mid, sizeof(burst_mid), true);
    TEST_ASSERT_TRUE(i2c_is_upload_active());
    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, '>');
    TEST_ASSERT_FALSE(i2c_is_upload_active());
    TEST_ASSERT_EQUAL_UINT(4, i2c_get_upload_buffer_len());
    TEST_ASSERT_EQUAL_MEMORY("<XY>", i2c_get_upload_buffer(), 4);

    /* Invalid len == 0 must NOT corrupt upload_buffer or subsequent registers */
    const uint8_t bad_zero[] = {I2C_ADMIN_UPLOAD_BURST, 0, I2C_ADMIN_DIR, DIRECTORY_LOG};
    push_i2c_burst_stream(bad_zero, sizeof(bad_zero), true);
    TEST_ASSERT_EQUAL_UINT8(DIRECTORY_SCHEDULE, simulate_i2c_read_reg(I2C_ADMIN_DIR));
    TEST_ASSERT_EQUAL_UINT(4, i2c_get_upload_buffer_len());

    /* Invalid len > 32 (33) must be discarded safely */
    const uint8_t bad_over[] = {I2C_ADMIN_UPLOAD_BURST, 33, '<','Z','>'};
    push_i2c_burst_stream(bad_over, sizeof(bad_over), true);
    TEST_ASSERT_EQUAL_UINT(4, i2c_get_upload_buffer_len());
    TEST_ASSERT_EQUAL_MEMORY("<XY>", i2c_get_upload_buffer(), 4);

    /* Write-only register reads 0x00 */
    TEST_ASSERT_EQUAL_HEX8(0x00, simulate_i2c_read_reg(I2C_ADMIN_UPLOAD_BURST));
}

static void test_transfer_registers_credit_throttled_implicit_heartbeat(void) {
    /* While STATE_OFF, transfer registers must NOT credit heartbeat */
    current_rpi_state = STATE_OFF;
    RESET_FAKE(reset_heatbeat_checking_timer);
    RESET_FAKE(clear_system_up_timer);
    mock_pico_set_time_us(1000000ULL);
    (void)simulate_i2c_read_reg(I2C_ADMIN_DOWNLOAD);
    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, '<');
    TEST_ASSERT_EQUAL_UINT(0, reset_heatbeat_checking_timer_fake.call_count);

    /* While STATE_ON, 0x42 read credits heartbeat once per >500ms window */
    current_rpi_state = STATE_ON;
    (void)simulate_i2c_read_reg(I2C_ADMIN_DOWNLOAD);
    TEST_ASSERT_EQUAL_UINT(1, reset_heatbeat_checking_timer_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, clear_system_up_timer_fake.call_count);

    /* Within 500ms -> throttled */
    mock_pico_set_time_us(1400000ULL);
    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, 'A');
    TEST_ASSERT_EQUAL_UINT(1, reset_heatbeat_checking_timer_fake.call_count);

    /* After >500ms -> 0x43 credits heartbeat */
    mock_pico_set_time_us(1600000ULL);
    simulate_i2c_write_reg(I2C_ADMIN_UPLOAD, 'B');
    TEST_ASSERT_EQUAL_UINT(2, reset_heatbeat_checking_timer_fake.call_count);

    /* After >500ms -> 0x4F burst credits heartbeat */
    mock_pico_set_time_us(2200000ULL);
    const uint8_t burst[] = {I2C_ADMIN_UPLOAD_BURST, 2, 'C','>'};
    push_i2c_burst_stream(burst, sizeof(burst), true);
    TEST_ASSERT_EQUAL_UINT(3, reset_heatbeat_checking_timer_fake.call_count);
}

static void test_ext_telemetry_registers_and_new_conf_validation(void) {
    /* Status flags reflect all 4 bits */
    power_get_cached_rpi_3v3_present_fake.return_val = true;
    power_was_hw_watchdog_reboot_fake.return_val = false;
    power_is_vin_recoverable_fake.return_val = true;
    is_usb_msc_device_mounted_fake.return_val = false;
    TEST_ASSERT_EQUAL_HEX8(WP5_EXT_FLAG_RPI_3V3_PRESENT | WP5_EXT_FLAG_VIN_RECOVERABLE,
                           simulate_i2c_read_reg(I2C_EXT_STATUS_FLAGS));

    power_was_hw_watchdog_reboot_fake.return_val = true;
    is_usb_msc_device_mounted_fake.return_val = true;
    TEST_ASSERT_EQUAL_HEX8(0x0F, simulate_i2c_read_reg(I2C_EXT_STATUS_FLAGS));

    /* Failover & watchdog reset counters are RO */
    power_get_failover_count_fake.return_val = 7;
    power_get_watchdog_reset_count_fake.return_val = 3;
    TEST_ASSERT_EQUAL_UINT8(7, simulate_i2c_read_reg(I2C_EXT_FAILOVER_COUNT));
    TEST_ASSERT_EQUAL_UINT8(3, simulate_i2c_read_reg(I2C_EXT_WATCHDOG_RESETS));
    simulate_i2c_write_reg(I2C_EXT_FAILOVER_COUNT, 99);
    simulate_i2c_write_reg(I2C_EXT_WATCHDOG_RESETS, 99);
    TEST_ASSERT_EQUAL_UINT8(7, simulate_i2c_read_reg(I2C_EXT_FAILOVER_COUNT));
    TEST_ASSERT_EQUAL_UINT8(3, simulate_i2c_read_reg(I2C_EXT_WATCHDOG_RESETS));

    /* CONF_LOW_VOLTAGE_DEBOUNCE (0x39): 0..60 valid, >60 rejected */
    RESET_FAKE(conf_set);
    simulate_i2c_write_reg(I2C_CONF_LOW_VOLTAGE_DEBOUNCE, 60);
    TEST_ASSERT_EQUAL_UINT(1, conf_set_fake.call_count);
    TEST_ASSERT_EQUAL_STRING(CONF_LOW_VOLTAGE_DEBOUNCE, conf_set_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT8(60, conf_set_fake.arg1_val);

    simulate_i2c_write_reg(I2C_CONF_LOW_VOLTAGE_DEBOUNCE, 61);
    TEST_ASSERT_EQUAL_UINT(1, conf_set_fake.call_count);

    /* CONF_EARLY_POWER_CUT (0x3A): 0..1 valid, >=2 rejected */
    simulate_i2c_write_reg(I2C_CONF_EARLY_POWER_CUT, 1);
    TEST_ASSERT_EQUAL_UINT(2, conf_set_fake.call_count);
    TEST_ASSERT_EQUAL_STRING(CONF_EARLY_POWER_CUT, conf_set_fake.arg0_val);
    TEST_ASSERT_EQUAL_UINT8(1, conf_set_fake.arg1_val);

    simulate_i2c_write_reg(I2C_CONF_EARLY_POWER_CUT, 2);
    TEST_ASSERT_EQUAL_UINT(2, conf_set_fake.call_count);
}

static void test_raw_binary_burst_preserves_delimiters_and_nul_bytes(void) {
    mock_pico_set_time_us(1000000ULL);
    i2c_reset_upload_buffer();

    const uint8_t raw_burst[] = {
        I2C_ADMIN_UPLOAD_BURST, 8,
        'W', 'O', 0x00, '<', '>', '|', 0xFF, '>'
    };
    push_i2c_burst_stream(raw_burst, sizeof(raw_burst), true);

    TEST_ASSERT_FALSE(i2c_is_upload_buffer_overflowed());
    TEST_ASSERT_EQUAL_UINT(8, i2c_get_upload_buffer_len());
    TEST_ASSERT_EQUAL_MEMORY(&raw_burst[2], i2c_get_upload_buffer(), 8);
    /* Must remain active even after '>' delimiter bytes */
    TEST_ASSERT_TRUE(i2c_is_raw_burst_active());
    TEST_ASSERT_TRUE(i2c_is_upload_active());

    /* Expires after 500 ms monotonic timeout */
    mock_pico_advance_time_us(I2C_BURST_STREAMING_TIMEOUT_US);
    TEST_ASSERT_FALSE(i2c_is_raw_burst_active());
    TEST_ASSERT_FALSE(i2c_is_upload_active());

    /* Reset clears active flag and buffer length immediately */
    push_i2c_burst_stream(raw_burst, sizeof(raw_burst), true);
    TEST_ASSERT_TRUE(i2c_is_upload_active());
    i2c_reset_upload_buffer();
    TEST_ASSERT_FALSE(i2c_is_upload_active());
    TEST_ASSERT_EQUAL_UINT(0, i2c_get_upload_buffer_len());
}

static void test_ota_admin_commands_dispatch_and_dir_resets_upload_only(void) {
    ota_handle_info_fake.return_val = ADMIN_STATUS_OK;
    ota_handle_begin_fake.return_val = ADMIN_STATUS_OK;
    ota_handle_write_page_fake.return_val = ADMIN_STATUS_OK;
    ota_handle_verify_fake.return_val = ADMIN_STATUS_OK;
    ota_handle_apply_fake.return_val = ADMIN_STATUS_OK;
    ota_handle_commit_fake.return_val = ADMIN_STATUS_OK;
    ota_handle_abort_fake.return_val = ADMIN_STATUS_OK;

    const uint16_t cmds[] = {
        I2C_ADMIN_PWD_CMD_OTA_INFO,
        I2C_ADMIN_PWD_CMD_OTA_BEGIN,
        I2C_ADMIN_PWD_CMD_OTA_WRITE_PAGE,
        I2C_ADMIN_PWD_CMD_OTA_VERIFY,
        I2C_ADMIN_PWD_CMD_OTA_APPLY,
        I2C_ADMIN_PWD_CMD_OTA_COMMIT,
        I2C_ADMIN_PWD_CMD_OTA_ABORT,
    };
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        simulate_i2c_write_reg(I2C_ADMIN_PASSWORD, (uint8_t)(cmds[i] >> 8));
        simulate_i2c_write_reg(I2C_ADMIN_COMMAND, (uint8_t)(cmds[i] & 0xFF));
        i2c_process_pending_admin_command();
        TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, simulate_i2c_read_reg(I2C_ADMIN_CONTEXT));
    }
    TEST_ASSERT_EQUAL_UINT(1, ota_handle_info_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, ota_handle_begin_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, ota_handle_write_page_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, ota_handle_verify_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, ota_handle_apply_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, ota_handle_commit_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(1, ota_handle_abort_fake.call_count);

    /* While OTA is active, a burst starting with '<' (page_index 0x003C) MUST be raw binary */
    ota_is_active_fake.return_val = true;
    simulate_i2c_write_reg(I2C_ADMIN_DIR, DIRECTORY_NONE);
    const uint8_t ota_page_hdr[] = {I2C_ADMIN_UPLOAD_BURST, 4, '<', 0x00, '>', 0x00};
    push_i2c_burst_stream(ota_page_hdr, sizeof(ota_page_hdr), true);
    TEST_ASSERT_EQUAL_UINT(4, i2c_get_upload_buffer_len());
    TEST_ASSERT_EQUAL_MEMORY(&ota_page_hdr[2], i2c_get_upload_buffer(), 4);
    TEST_ASSERT_TRUE(i2c_is_raw_burst_active());

    /* Re-writing same I2C_ADMIN_DIR resets upload buffer without clearing download state */
    simulate_i2c_write_reg(I2C_ADMIN_DIR, DIRECTORY_NONE);
    TEST_ASSERT_EQUAL_UINT(0, i2c_get_upload_buffer_len());
    TEST_ASSERT_EQUAL_UINT(0, file_admin_clear_download_state_fake.call_count);
}

static void test_quiet_inspection_admin_commands_suppress_routine_debug_log(void) {
    /* Quiet read-only commands on success must emit zero debug_log calls */
    ota_handle_info_fake.return_val = ADMIN_STATUS_OK;
    file_admin_log_ram_snapshot_fake.return_val = ADMIN_STATUS_OK;
    file_admin_log_tail_fake.return_val = ADMIN_STATUS_OK;
    file_admin_load_chunk_fake.return_val = ADMIN_STATUS_OK;
    file_admin_download_resend_fake.return_val = ADMIN_STATUS_OK;
    file_admin_download_is_quiet_fake.return_val = true;

    const uint16_t quiet_cmds[] = {
        I2C_ADMIN_PWD_CMD_OTA_INFO,
        I2C_ADMIN_PWD_CMD_LOG_RAM_SNAPSHOT,
        I2C_ADMIN_PWD_CMD_LOG_TAIL,
        I2C_ADMIN_PWD_CMD_FILE_DOWNLOAD_NEXT,
        I2C_ADMIN_PWD_CMD_DOWNLOAD_RESEND,
    };
    debug_log_calls = 0;
    for (size_t i = 0; i < sizeof(quiet_cmds) / sizeof(quiet_cmds[0]); i++) {
        simulate_i2c_write_reg(I2C_ADMIN_PASSWORD, (uint8_t)(quiet_cmds[i] >> 8));
        simulate_i2c_write_reg(I2C_ADMIN_COMMAND, (uint8_t)(quiet_cmds[i] & 0xFF));
        i2c_process_pending_admin_command();
        TEST_ASSERT_EQUAL_HEX8(ADMIN_STATUS_OK, simulate_i2c_read_reg(I2C_ADMIN_CONTEXT));
    }
    TEST_ASSERT_EQUAL_UINT(0u, debug_log_calls);

    /* Failures MUST still log even when quiet */
    ota_handle_info_fake.return_val = ADMIN_STATUS_IO_ERROR;
    simulate_i2c_write_reg(I2C_ADMIN_PASSWORD, (uint8_t)(I2C_ADMIN_PWD_CMD_OTA_INFO >> 8));
    simulate_i2c_write_reg(I2C_ADMIN_COMMAND, (uint8_t)(I2C_ADMIN_PWD_CMD_OTA_INFO & 0xFF));
    i2c_process_pending_admin_command();
    TEST_ASSERT_EQUAL_UINT(1u, debug_log_calls);

    file_admin_log_tail_fake.return_val = ADMIN_STATUS_FILE_NOT_FOUND;
    simulate_i2c_write_reg(I2C_ADMIN_PASSWORD, (uint8_t)(I2C_ADMIN_PWD_CMD_LOG_TAIL >> 8));
    simulate_i2c_write_reg(I2C_ADMIN_COMMAND, (uint8_t)(I2C_ADMIN_PWD_CMD_LOG_TAIL & 0xFF));
    i2c_process_pending_admin_command();
    TEST_ASSERT_EQUAL_UINT(2u, debug_log_calls);

    file_admin_load_chunk_fake.return_val = ADMIN_STATUS_IO_ERROR;
    simulate_i2c_write_reg(I2C_ADMIN_PASSWORD, (uint8_t)(I2C_ADMIN_PWD_CMD_FILE_DOWNLOAD_NEXT >> 8));
    simulate_i2c_write_reg(I2C_ADMIN_COMMAND, (uint8_t)(I2C_ADMIN_PWD_CMD_FILE_DOWNLOAD_NEXT & 0xFF));
    i2c_process_pending_admin_command();
    TEST_ASSERT_EQUAL_UINT(3u, debug_log_calls);

    /* Non-quiet 0xA560 and mutating commands MUST still log */
    file_admin_download_is_quiet_fake.return_val = false;
    file_admin_load_chunk_fake.return_val = ADMIN_STATUS_OK;
    file_admin_log_truncate_fake.return_val = ADMIN_STATUS_OK;
    ota_handle_begin_fake.return_val = ADMIN_STATUS_OK;

    debug_log_calls = 0;
    const uint16_t logged_cmds[] = {
        I2C_ADMIN_PWD_CMD_FILE_DOWNLOAD_NEXT,
        I2C_ADMIN_PWD_CMD_LOG_TRUNCATE,
        I2C_ADMIN_PWD_CMD_OTA_BEGIN,
    };
    for (size_t i = 0; i < sizeof(logged_cmds) / sizeof(logged_cmds[0]); i++) {
        simulate_i2c_write_reg(I2C_ADMIN_PASSWORD, (uint8_t)(logged_cmds[i] >> 8));
        simulate_i2c_write_reg(I2C_ADMIN_COMMAND, (uint8_t)(logged_cmds[i] & 0xFF));
        i2c_process_pending_admin_command();
    }
    TEST_ASSERT_EQUAL_UINT(3u, debug_log_calls);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_i2c_slave_request_in_isr_uses_busy_wait_not_sleep);
    RUN_TEST(test_i2c_admin_shutdown_poweroff_is_deferred_out_of_isr);
    RUN_TEST(test_i2c_admin_shutdown_reboot_is_deferred_out_of_isr);
    RUN_TEST(test_i2c_admin_shutdown_ignores_invalid_values);
    RUN_TEST(test_i2c_admin_shutdown_latest_request_wins_before_drain);
    RUN_TEST(test_i2c_admin_shutdown_and_admin_command_both_process);
    RUN_TEST(test_unpack_filename_valid_packet);
    RUN_TEST(test_unpack_filename_exact_max_len_succeeds);
    RUN_TEST(test_unpack_filename_oversized_rejected_without_overflow);
    RUN_TEST(test_unpack_filename_non_nul_terminated_heap_input);
    RUN_TEST(test_unpack_filename_rejects_embedded_nul);
    RUN_TEST(test_unpack_filename_overlapping_inplace_succeeds);
    RUN_TEST(test_apply_schedule_script_rejects_path_traversal);
    RUN_TEST(test_apply_schedule_script_in_place_does_not_delete_source_wpi);
    RUN_TEST(test_apply_schedule_script_copy_failure_preserves_existing_schedule);
    RUN_TEST(test_i2c_finish_resets_index_so_single_byte_probe_cannot_desync_writes);
    RUN_TEST(test_i2c_repeated_start_read_after_finish_uses_cached_index);
    RUN_TEST(test_admin_dir_and_upload_ignored_while_command_pending);
    RUN_TEST(test_i2c_quiet_timing_is_monotonic_across_powman_dst_rollback);
    RUN_TEST(test_heartbeat_throttle_is_monotonic_across_powman_dst_rollback);
    RUN_TEST(test_i2c_admin_print_product_info_includes_plopli_suffix);
    RUN_TEST(test_upload_frame_active_tracks_begin_end_and_dir_change);
    RUN_TEST(test_upload_frame_active_refreshes_and_expires_after_timeout);
    RUN_TEST(test_upload_frame_active_clears_on_buffer_overflow);
    RUN_TEST(test_rx8025_time_writes_schedule_coalesced_sync_not_sync_in_isr);
    RUN_TEST(test_i2c0_timeout_preserves_cached_tmp112_and_aborts_rmw);
    RUN_TEST(test_upload_coalesced_rx_fifo_writes_self_sync_without_injecting_0x43);
    RUN_TEST(test_file_transfer_active_combines_upload_and_download);
    RUN_TEST(test_ext_magic_and_caps_are_read_only);
    RUN_TEST(test_ext_param_rw_and_guarded_while_command_pending);
    RUN_TEST(test_log_ext_admin_commands_dispatch);
    RUN_TEST(test_burst_upload_self_syncs_and_rejects_invalid_lengths);
    RUN_TEST(test_transfer_registers_credit_throttled_implicit_heartbeat);
    RUN_TEST(test_ext_telemetry_registers_and_new_conf_validation);
    RUN_TEST(test_raw_binary_burst_preserves_delimiters_and_nul_bytes);
    RUN_TEST(test_ota_admin_commands_dispatch_and_dir_resets_upload_only);
    RUN_TEST(test_quiet_inspection_admin_commands_suppress_routine_debug_log);
    return UNITY_END();
}
