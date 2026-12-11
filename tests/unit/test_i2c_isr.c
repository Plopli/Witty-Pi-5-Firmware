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

    wp5_i2c_slave_init_fake.custom_fake = capture_wp5_i2c_slave_init;
    i2c_devices_init();
    TEST_ASSERT_NOT_NULL(captured_slave_handler);
}

void tearDown(void) {
}

static void test_i2c_slave_request_in_isr_uses_busy_wait_not_sleep(void) {
    mock_pico_i2c_push_rx_byte(I2C_FW_ID);

    mock_pico_set_in_isr(true);
    captured_slave_handler(i2c1, I2C_SLAVE_RECEIVE);
    captured_slave_handler(i2c1, I2C_SLAVE_REQUEST);
    captured_slave_handler(i2c1, I2C_SLAVE_FINISH);
    mock_pico_set_in_isr(false);

    TEST_ASSERT_EQUAL_UINT32(0, mock_pico_get_sleep_in_isr_count());
    TEST_ASSERT_EQUAL_UINT64(7, mock_pico_get_busy_wait_us_total());
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_i2c_tx_count());
    TEST_ASSERT_EQUAL_HEX8(FIRMWARE_ID, mock_pico_i2c_pop_tx_byte());
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_i2c_slave_request_in_isr_uses_busy_wait_not_sleep);
    return UNITY_END();
}
