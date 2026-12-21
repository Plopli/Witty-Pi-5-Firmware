#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "conf.h"
#include "i2c.h"
#include "usb_msc_device.h"
#include "log.h"
#include "ff.h"

DEFINE_FFF_GLOBALS;

extern int conf_serialize(const conf_obj_t *obj, char *buffer, uint16_t buf_size);
extern bool conf_parse(const char *str, conf_obj_t *obj);
extern bool load_from_file(const char *path, conf_obj_t *obj);
extern bool conf_remove(conf_obj_t *obj, const char *key);
extern bool conf_contains(conf_obj_t *obj, const char *key);

FAKE_VALUE_FUNC(FRESULT, f_open, FIL *, const char *, BYTE);
FAKE_VALUE_FUNC(FRESULT, f_read, FIL *, void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_write, FIL *, const void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_sync, FIL *);
FAKE_VALUE_FUNC(FRESULT, f_close, FIL *);
FAKE_VALUE_FUNC(FRESULT, f_stat, const char *, FILINFO *);

FAKE_VALUE_FUNC(bool, is_usb_msc_device_mounted);
FAKE_VALUE_FUNC(bool, i2c_external_slave_is_quiet, uint32_t);
FAKE_VALUE_FUNC(bool, i2c_is_upload_active);
FAKE_VALUE_FUNC(bool, ota_is_active);
FAKE_VALUE_FUNC(bool, i2c_external_slave_pause);
FAKE_VOID_FUNC(i2c_external_slave_resume);

void debug_log(const char *fmt, ...) {
    (void)fmt;
}

static UINT mock_file_size = 0;
static const char *mock_file_content = NULL;

static FRESULT fake_f_read_max(FIL *fp, void *dst, UINT len, UINT *read_bytes) {
    (void)fp;
    if (mock_file_content != NULL) {
        UINT to_copy = mock_file_size;
        if (to_copy > len) {
            to_copy = len;
        }
        memcpy(dst, mock_file_content, to_copy);
        *read_bytes = to_copy;
        return FR_OK;
    }
    /* Simulate file whose size fills all of requested len */
    memset(dst, ' ', len);
    *read_bytes = len;
    return FR_OK;
}

static uint32_t cb_call_count = 0;
static char cb_last_key[CONF_MAX_KEY_LENGTH];
static uint8_t cb_last_old = 0;
static uint8_t cb_last_new = 0;

static void record_item_changed(const char *key, uint8_t old_val, uint8_t new_val) {
    cb_call_count++;
    strncpy(cb_last_key, key, sizeof(cb_last_key) - 1);
    cb_last_key[sizeof(cb_last_key) - 1] = '\0';
    cb_last_old = old_val;
    cb_last_new = new_val;
}

static FRESULT fake_f_write_ok(FIL *fp, const void *src, UINT len, UINT *written) {
    (void)fp;
    (void)src;
    if (written) {
        *written = len;
    }
    return FR_OK;
}

static uint16_t fake_stat_fdate = 1;
static uint16_t fake_stat_ftime = 1;

static FRESULT fake_f_stat_cb(const char *path, FILINFO *info) {
    (void)path;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->fdate = fake_stat_fdate;
        info->ftime = fake_stat_ftime;
    }
    return FR_OK;
}

void setUp(void) {
    mock_pico_reset();
    mock_file_size = 0;
    mock_file_content = NULL;
    cb_call_count = 0;
    memset(cb_last_key, 0, sizeof(cb_last_key));
    cb_last_old = 0;
    cb_last_new = 0;
    fake_stat_fdate = 1;
    fake_stat_ftime = 1;

    RESET_FAKE(f_open);
    RESET_FAKE(f_read);
    RESET_FAKE(f_write);
    RESET_FAKE(f_sync);
    RESET_FAKE(f_close);
    RESET_FAKE(f_stat);
    RESET_FAKE(is_usb_msc_device_mounted);
    RESET_FAKE(i2c_external_slave_is_quiet);
    RESET_FAKE(i2c_is_upload_active);
    RESET_FAKE(ota_is_active);
    RESET_FAKE(i2c_external_slave_pause);
    RESET_FAKE(i2c_external_slave_resume);
    FFF_RESET_HISTORY();

    f_open_fake.return_val = FR_OK;
    f_read_fake.custom_fake = fake_f_read_max;
    f_write_fake.custom_fake = fake_f_write_ok;
    f_stat_fake.custom_fake = fake_f_stat_cb;
    f_close_fake.return_val = FR_OK;
    f_sync_fake.return_val = FR_OK;
    i2c_is_upload_active_fake.return_val = false;
    memset(&config, 0, sizeof(config));
}

void tearDown(void) {
}

static void test_conf_serialize_exact_boundary_sweep_has_no_overflow(void) {
    conf_obj_t obj = {0};
    strcpy(obj.items[0].key, "A");
    obj.items[0].value = 1;
    strcpy(obj.items[1].key, "B");
    obj.items[1].value = 255;
    obj.count = 2;

    const char *expected = "{\n\"A\":1,\n\"B\":255\n}";
    size_t expected_len = strlen(expected); /* 17 bytes, needs 18 with NUL */

    for (uint16_t sz = 1; sz <= expected_len + 2; sz++) {
        char *buf = malloc(sz);
        TEST_ASSERT_NOT_NULL(buf);
        memset(buf, 0xAA, sz);

        int rc = conf_serialize(&obj, buf, sz);
        if (sz <= expected_len) {
            TEST_ASSERT_EQUAL_INT(-1, rc);
        } else {
            TEST_ASSERT_EQUAL_INT((int)expected_len, rc);
            TEST_ASSERT_EQUAL_STRING(expected, buf);
        }
        free(buf);
    }
}

static void test_conf_serialize_empty_object_boundaries(void) {
    conf_obj_t obj = {0};
    const char *expected = "{\n\n}";
    size_t expected_len = strlen(expected); /* 4 bytes, needs 5 with NUL */

    for (uint16_t sz = 1; sz <= expected_len + 2; sz++) {
        char *buf = malloc(sz);
        TEST_ASSERT_NOT_NULL(buf);
        int rc = conf_serialize(&obj, buf, sz);
        if (sz <= expected_len) {
            TEST_ASSERT_EQUAL_INT(-1, rc);
        } else {
            TEST_ASSERT_EQUAL_INT((int)expected_len, rc);
            TEST_ASSERT_EQUAL_STRING(expected, buf);
        }
        free(buf);
    }
}

static void test_load_from_file_bounds_read_to_leave_room_for_nul(void) {
    conf_obj_t obj = {0};
    UINT max_buf_size = CONF_MAX_KEY_LENGTH * CONF_MAX_ITEMS + CONF_MAX_ITEMS + 32;

    /* mock_file_content == NULL causes fake_f_read_max to fill the full requested len */
    bool ok = load_from_file("/conf/WittyPi5.conf", &obj);

    TEST_ASSERT_FALSE(ok);
    TEST_ASSERT_EQUAL_UINT(1, f_read_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(max_buf_size - 1, f_read_fake.arg2_val);
}

static void test_load_from_file_parses_valid_json(void) {
    conf_obj_t obj = {0};
    const char *json = "{\n\"ADDRESS\":81,\n\"LOG_TO_FILE\":1\n}";
    mock_file_content = json;
    mock_file_size = (UINT)strlen(json);

    TEST_ASSERT_TRUE(load_from_file("/conf/WittyPi5.conf", &obj));
    TEST_ASSERT_EQUAL_UINT8(2, obj.count);
    TEST_ASSERT_EQUAL_STRING("ADDRESS", obj.items[0].key);
    TEST_ASSERT_EQUAL_UINT8(81, obj.items[0].value);
    TEST_ASSERT_EQUAL_STRING("LOG_TO_FILE", obj.items[1].key);
    TEST_ASSERT_EQUAL_UINT8(1, obj.items[1].value);
}

static void test_conf_sync_preserves_callbacks_by_key_fires_changed_and_prunes_unknown(void) {
    /* Initialize cleanly from missing file -> default_config */
    f_stat_fake.custom_fake = NULL;
    f_stat_fake.return_val = FR_NO_PATH;
    mock_file_content = NULL;
    conf_init();

    TEST_ASSERT_TRUE(register_item_changed_callback(CONF_OVER_TEMP_POINT, record_item_changed));
    TEST_ASSERT_EQUAL_UINT8(0, conf_get(CONF_OVER_TEMP_POINT));

    /* Disk file changed: reordered, includes unknown BOGUS key, omits many defaults, updates OVER_TEMP_POINT */
    const char *disk_json = "{\n\"BOGUS\":99,\n\"OVER_TEMP_POINT\":55,\n\"ADDRESS\":81\n}";
    mock_file_content = disk_json;
    mock_file_size = (UINT)strlen(disk_json);
    fake_stat_fdate = 2;
    fake_stat_ftime = 3;
    f_stat_fake.custom_fake = fake_f_stat_cb;

    conf_sync();

    /* Callback fired with (CONF_OVER_TEMP_POINT, 0, 55) */
    TEST_ASSERT_EQUAL_UINT32(1, cb_call_count);
    TEST_ASSERT_EQUAL_STRING(CONF_OVER_TEMP_POINT, cb_last_key);
    TEST_ASSERT_EQUAL_UINT8(0, cb_last_old);
    TEST_ASSERT_EQUAL_UINT8(55, cb_last_new);

    /* Unknown key pruned, missing defaults restored */
    TEST_ASSERT_FALSE(conf_contains(&config, "BOGUS"));
    TEST_ASSERT_TRUE(conf_contains(&config, CONF_LOG_TO_FILE));
    TEST_ASSERT_EQUAL_UINT8(55, conf_get(CONF_OVER_TEMP_POINT));

    /* Callback stays bound to CONF_OVER_TEMP_POINT, NOT shifted onto CONF_ADDRESS */
    cb_call_count = 0;
    conf_set(CONF_ADDRESS, 82);
    TEST_ASSERT_EQUAL_UINT32(0, cb_call_count);

    conf_set(CONF_OVER_TEMP_POINT, 60);
    TEST_ASSERT_EQUAL_UINT32(1, cb_call_count);
    TEST_ASSERT_EQUAL_STRING(CONF_OVER_TEMP_POINT, cb_last_key);
    TEST_ASSERT_EQUAL_UINT8(55, cb_last_old);
    TEST_ASSERT_EQUAL_UINT8(60, cb_last_new);
}

static void test_conf_reset_preserves_callbacks_and_notifies_changed_items(void) {
    f_stat_fake.custom_fake = NULL;
    f_stat_fake.return_val = FR_NO_PATH;
    conf_init();

    TEST_ASSERT_TRUE(register_item_changed_callback(CONF_OVER_TEMP_POINT, record_item_changed));
    conf_set(CONF_OVER_TEMP_POINT, 70);
    TEST_ASSERT_EQUAL_UINT32(1, cb_call_count);

    cb_call_count = 0;
    conf_reset();

    TEST_ASSERT_EQUAL_UINT32(1, cb_call_count);
    TEST_ASSERT_EQUAL_STRING(CONF_OVER_TEMP_POINT, cb_last_key);
    TEST_ASSERT_EQUAL_UINT8(70, cb_last_old);
    TEST_ASSERT_EQUAL_UINT8(0, cb_last_new);

    /* Still registered on CONF_OVER_TEMP_POINT after reset */
    cb_call_count = 0;
    conf_set(CONF_OVER_TEMP_POINT, 45);
    TEST_ASSERT_EQUAL_UINT32(1, cb_call_count);
}

static void test_conf_remove_shifts_callbacks_with_items(void) {
    conf_obj_t obj = {0};
    strcpy(obj.items[0].key, "FIRST");
    obj.items[0].value = 1;
    strcpy(obj.items[1].key, "SECOND");
    obj.items[1].value = 2;
    obj.items[1].callback = record_item_changed;
    obj.count = 2;

    TEST_ASSERT_TRUE(conf_remove(&obj, "FIRST"));
    TEST_ASSERT_EQUAL_UINT8(1, obj.count);
    TEST_ASSERT_EQUAL_STRING("SECOND", obj.items[0].key);
    TEST_ASSERT_EQUAL_PTR(record_item_changed, obj.items[0].callback);
    TEST_ASSERT_NULL(obj.items[1].callback);
}

static void test_conf_parse_rejects_empty_non_digit_and_overflow_values(void) {
    conf_obj_t obj = {0};

    TEST_ASSERT_FALSE(conf_parse("{\"ADDRESS\":}", &obj));
    TEST_ASSERT_FALSE(conf_parse("{\"ADDRESS\":abc}", &obj));
    TEST_ASSERT_FALSE(conf_parse("{\"ADDRESS\":256}", &obj));
    TEST_ASSERT_FALSE(conf_parse("{\"ADDRESS\":100000000}", &obj));

    TEST_ASSERT_TRUE(conf_parse("{\"ADDRESS\":0,\"LOG_TO_FILE\":255}", &obj));
    TEST_ASSERT_EQUAL_UINT8(0, obj.items[0].value);
    TEST_ASSERT_EQUAL_UINT8(255, obj.items[1].value);
}

static void test_process_conf_task_defers_flush_while_upload_active(void) {
    mock_pico_set_time_us(6000000ULL);
    is_usb_msc_device_mounted_fake.return_val = false;
    i2c_external_slave_is_quiet_fake.return_val = true;
    i2c_is_upload_active_fake.return_val = true;

    conf_init();
    conf_set(CONF_BLINK_LED, 123);
    RESET_FAKE(f_open);
    f_open_fake.return_val = FR_OK;

    process_conf_task();
    TEST_ASSERT_EQUAL_UINT(0, f_open_fake.call_count);

    i2c_is_upload_active_fake.return_val = false;
    process_conf_task();
    TEST_ASSERT_TRUE(f_open_fake.call_count > 0);
}

static void test_ext_power_conf_defaults_roundtrip_and_sanitize(void) {
    f_stat_fake.custom_fake = NULL;
    f_stat_fake.return_val = FR_NO_PATH;
    mock_file_content = NULL;
    conf_init();

    TEST_ASSERT_TRUE(conf_contains(&config, CONF_LOW_VOLTAGE_DEBOUNCE));
    TEST_ASSERT_TRUE(conf_contains(&config, CONF_EARLY_POWER_CUT));
    TEST_ASSERT_EQUAL_UINT8(0, conf_get(CONF_LOW_VOLTAGE_DEBOUNCE));
    TEST_ASSERT_EQUAL_UINT8(0, conf_get(CONF_EARLY_POWER_CUT));

    conf_set(CONF_LOW_VOLTAGE_DEBOUNCE, 15);
    conf_set(CONF_EARLY_POWER_CUT, 1);

    char buf[CONF_MAX_KEY_LENGTH * CONF_MAX_ITEMS + CONF_MAX_ITEMS + 32];
    int len = conf_serialize(&config, buf, (uint16_t)sizeof(buf));
    TEST_ASSERT_TRUE(len > 0);
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"lowVoltageDebounce\":15"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"earlyPowerCut\":1"));

    conf_obj_t parsed = {0};
    TEST_ASSERT_TRUE(conf_parse(buf, &parsed));
    TEST_ASSERT_EQUAL_UINT8(43, parsed.count);

    /* Sanitize out-of-range values from disk back to 0 (start from clean RAM) */
    f_stat_fake.custom_fake = NULL;
    f_stat_fake.return_val = FR_NO_PATH;
    mock_file_content = NULL;
    conf_init();

    const char *bad_json = "{\n\"lowVoltageDebounce\":61,\n\"earlyPowerCut\":2\n}";
    mock_file_content = bad_json;
    mock_file_size = (UINT)strlen(bad_json);
    fake_stat_fdate = 4;
    fake_stat_ftime = 5;
    f_stat_fake.custom_fake = fake_f_stat_cb;

    conf_sync();
    TEST_ASSERT_EQUAL_UINT8(0, conf_get(CONF_LOW_VOLTAGE_DEBOUNCE));
    TEST_ASSERT_EQUAL_UINT8(0, conf_get(CONF_EARLY_POWER_CUT));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_conf_serialize_exact_boundary_sweep_has_no_overflow);
    RUN_TEST(test_conf_serialize_empty_object_boundaries);
    RUN_TEST(test_load_from_file_bounds_read_to_leave_room_for_nul);
    RUN_TEST(test_load_from_file_parses_valid_json);
    RUN_TEST(test_conf_sync_preserves_callbacks_by_key_fires_changed_and_prunes_unknown);
    RUN_TEST(test_conf_reset_preserves_callbacks_and_notifies_changed_items);
    RUN_TEST(test_conf_remove_shifts_callbacks_with_items);
    RUN_TEST(test_conf_parse_rejects_empty_non_digit_and_overflow_values);
    RUN_TEST(test_process_conf_task_defers_flush_while_upload_active);
    RUN_TEST(test_ext_power_conf_defaults_roundtrip_and_sanitize);
    return UNITY_END();
}
