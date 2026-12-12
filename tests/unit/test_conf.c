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

FAKE_VALUE_FUNC(FRESULT, f_open, FIL *, const char *, BYTE);
FAKE_VALUE_FUNC(FRESULT, f_read, FIL *, void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_write, FIL *, const void *, UINT, UINT *);
FAKE_VALUE_FUNC(FRESULT, f_sync, FIL *);
FAKE_VALUE_FUNC(FRESULT, f_close, FIL *);
FAKE_VALUE_FUNC(FRESULT, f_stat, const char *, FILINFO *);

FAKE_VALUE_FUNC(bool, is_usb_msc_device_mounted);
FAKE_VALUE_FUNC(bool, i2c_external_slave_is_quiet, uint32_t);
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

void setUp(void) {
    mock_pico_reset();
    mock_file_size = 0;
    mock_file_content = NULL;

    RESET_FAKE(f_open);
    RESET_FAKE(f_read);
    RESET_FAKE(f_write);
    RESET_FAKE(f_sync);
    RESET_FAKE(f_close);
    RESET_FAKE(f_stat);
    RESET_FAKE(is_usb_msc_device_mounted);
    RESET_FAKE(i2c_external_slave_is_quiet);
    RESET_FAKE(i2c_external_slave_pause);
    RESET_FAKE(i2c_external_slave_resume);
    FFF_RESET_HISTORY();

    f_open_fake.return_val = FR_OK;
    f_read_fake.custom_fake = fake_f_read_max;
    f_close_fake.return_val = FR_OK;
    f_sync_fake.return_val = FR_OK;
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

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_conf_serialize_exact_boundary_sweep_has_no_overflow);
    RUN_TEST(test_conf_serialize_empty_object_boundaries);
    RUN_TEST(test_load_from_file_bounds_read_to_leave_room_for_nul);
    RUN_TEST(test_load_from_file_parses_valid_json);
    return UNITY_END();
}
