#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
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
#include "main.h"
#include "product.h"
#include "log.h"
#include "ff.h"

DEFINE_FFF_GLOBALS;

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
FAKE_VALUE_FUNC(bool, file_copy, const char *, const char *);

FAKE_VALUE_FUNC(bool, conf_set, const char *, uint8_t);
FAKE_VOID_FUNC(conf_reset);
FAKE_VOID_FUNC(conf_sync);

FAKE_VALUE_FUNC(bool, rtc_set_timestamp, int64_t);
FAKE_VOID_FUNC(rtc_sync_powman_timer);

FAKE_VALUE_FUNC(uint8_t, get_power_mode);
FAKE_VALUE_FUNC(uint8_t, get_action_reason);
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

FAKE_VALUE_FUNC(FRESULT, f_opendir, DIR *, const char *);
FAKE_VALUE_FUNC(FRESULT, f_readdir, DIR *, FILINFO *);
FAKE_VALUE_FUNC(FRESULT, f_closedir, DIR *);

uint8_t conf_get(const char *key) {
    if (strcmp(key, CONF_ADDRESS) == 0) {
        return I2C_SLAVE_ADDR;
    }
    return 0;
}

void debug_log(const char *fmt, ...) {
    (void)fmt;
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

    RESET_FAKE(wp5_i2c_slave_init);
    RESET_FAKE(wp5_i2c_slave_deinit);
    RESET_FAKE(read_voltage_mv);
    RESET_FAKE(read_current_ma);
    RESET_FAKE(is_log_saving_to_file);
    RESET_FAKE(save_logs_to_file);
    RESET_FAKE(flash_fatfs_init);
    RESET_FAKE(unmount_fatfs);
    RESET_FAKE(mount_fatfs);
    RESET_FAKE(create_default_dirs);
    RESET_FAKE(file_exists);
    RESET_FAKE(file_copy);
    RESET_FAKE(conf_set);
    RESET_FAKE(conf_reset);
    RESET_FAKE(conf_sync);
    RESET_FAKE(rtc_set_timestamp);
    RESET_FAKE(rtc_sync_powman_timer);
    RESET_FAKE(get_power_mode);
    RESET_FAKE(get_action_reason);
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
    RESET_FAKE(f_opendir);
    RESET_FAKE(f_readdir);
    RESET_FAKE(f_closedir);
    FFF_RESET_HISTORY();

    request_shutdown_fake.return_val = true;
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

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_i2c_slave_request_in_isr_uses_busy_wait_not_sleep);
    RUN_TEST(test_i2c_admin_shutdown_poweroff_is_deferred_out_of_isr);
    RUN_TEST(test_i2c_admin_shutdown_reboot_is_deferred_out_of_isr);
    RUN_TEST(test_i2c_admin_shutdown_ignores_invalid_values);
    RUN_TEST(test_i2c_admin_shutdown_latest_request_wins_before_drain);
    RUN_TEST(test_i2c_admin_shutdown_and_admin_command_both_process);
    return UNITY_END();
}
