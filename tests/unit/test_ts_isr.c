#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "ts.h"
#include "i2c.h"
#include "conf.h"
#include "gpio.h"
#include "hardware/gpio.h"
#include "log.h"
#include "hardware/i2c.h"
#include "pico/error.h"

DEFINE_FFF_GLOBALS;

extern void on_temp_point_conf_changed(const char *key, uint8_t old_val, uint8_t new_val);
extern int32_t get_12bits_temperature_mc(uint8_t msb, uint8_t lsb);

static uint8_t fake_vregs[256];

static int8_t capture_set_vreg(uint8_t idx, uint8_t val) {
    fake_vregs[idx] = val;
    return 1;
}

static uint8_t fake_conf_get_negative(const char *key) {
    if (strcmp(key, CONF_BELOW_TEMP_POINT) == 0) {
        return (uint8_t)(int8_t)-5; /* 0xFB */
    }
    if (strcmp(key, CONF_OVER_TEMP_POINT) == 0) {
        return (uint8_t)(int8_t)-20; /* 0xEC */
    }
    return 0;
}

static gpio_event_callback_t captured_ts_irq_cb = NULL;

static bool capture_gpio_register_callback(uint8_t gpio, uint32_t event_mask, gpio_event_callback_t callback) {
    if (gpio == GPIO_TS_INT && (event_mask & GPIO_IRQ_EDGE_FALL)) {
        captured_ts_irq_cb = callback;
    }
    return true;
}

FAKE_VALUE_FUNC(bool, gpio_register_callback, uint8_t, uint32_t, gpio_event_callback_t);
FAKE_VALUE_FUNC(uint8_t, get_virtual_register, uint8_t);
FAKE_VALUE_FUNC(int8_t, set_virtual_register, uint8_t, uint8_t);
FAKE_VALUE_FUNC(uint8_t, conf_get, const char *);
FAKE_VALUE_FUNC(bool, register_item_changed_callback, const char *, item_changed_callback_t);
FAKE_VALUE_FUNC(int, i2c_read_timeout_us, i2c_inst_t *, uint8_t, uint8_t *, size_t, bool, uint);

static uint32_t below_calls;
static uint32_t over_calls;
static bool below_was_in_isr;
static bool over_was_in_isr;
static uint8_t fake_alert_byte;

static void on_below_temp(void) {
    below_calls++;
    below_was_in_isr = mock_pico_is_in_isr();
}

static void on_over_temp(void) {
    over_calls++;
    over_was_in_isr = mock_pico_is_in_isr();
}

static int mock_smbus_alert_read_ok(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len, bool nostop, uint timeout_us) {
    (void)i2c;
    (void)addr;
    (void)nostop;
    TEST_ASSERT_TRUE(mock_pico_are_irqs_disabled());
    TEST_ASSERT_EQUAL_UINT(1, len);
    TEST_ASSERT_EQUAL_UINT(I2C_MASTER_TIMEOUT_US, timeout_us);
    *dst = fake_alert_byte;
    return 1;
}

void debug_log(const char *fmt, ...) {
    (void)fmt;
}

void setUp(void) {
    mock_pico_reset();
    captured_ts_irq_cb = NULL;
    below_calls = 0;
    over_calls = 0;
    below_was_in_isr = false;
    over_was_in_isr = false;
    fake_alert_byte = 0;

    RESET_FAKE(gpio_register_callback);
    RESET_FAKE(get_virtual_register);
    RESET_FAKE(set_virtual_register);
    RESET_FAKE(conf_get);
    RESET_FAKE(register_item_changed_callback);
    RESET_FAKE(i2c_read_timeout_us);
    FFF_RESET_HISTORY();

    gpio_register_callback_fake.custom_fake = capture_gpio_register_callback;
    set_virtual_register_fake.return_val = 1;
    register_item_changed_callback_fake.return_val = true;

    ts_init(on_below_temp, on_over_temp);
    TEST_ASSERT_NOT_NULL(captured_ts_irq_cb);

    RESET_FAKE(get_virtual_register);
    RESET_FAKE(set_virtual_register);
    RESET_FAKE(i2c_read_timeout_us);
}

void tearDown(void) {
}

static void test_ts_gpio_irq_defers_i2c_and_over_temp_callback_out_of_isr(void) {
    mock_pico_set_in_isr(true);
    captured_ts_irq_cb();
    mock_pico_set_in_isr(false);

    TEST_ASSERT_EQUAL_UINT(0, i2c_read_timeout_us_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, get_virtual_register_fake.call_count);
    TEST_ASSERT_EQUAL_UINT32(0, over_calls);
    TEST_ASSERT_EQUAL_UINT32(0, below_calls);
    TEST_ASSERT_TRUE(ts_has_pending_alert());

    fake_alert_byte = (TMP112_ADDRESS << 1) | 0u; /* over-temperature alert */
    i2c_read_timeout_us_fake.custom_fake = mock_smbus_alert_read_ok;

    TEST_ASSERT_TRUE(ts_take_gpio_alert());
    TEST_ASSERT_FALSE(ts_has_pending_alert());
    ts_process_alert();

    TEST_ASSERT_EQUAL_UINT(1, i2c_read_timeout_us_fake.call_count);
    TEST_ASSERT_FALSE(mock_pico_are_irqs_disabled());
    TEST_ASSERT_EQUAL_UINT32(1, over_calls);
    TEST_ASSERT_EQUAL_UINT32(0, below_calls);
    TEST_ASSERT_FALSE(over_was_in_isr);
    TEST_ASSERT_FALSE(ts_take_gpio_alert());
}

static void test_ts_deferred_below_temp_alert_dispatches_below_callback(void) {
    mock_pico_set_in_isr(true);
    captured_ts_irq_cb();
    mock_pico_set_in_isr(false);

    fake_alert_byte = (TMP112_ADDRESS << 1) | 1u; /* below-temperature alert */
    i2c_read_timeout_us_fake.custom_fake = mock_smbus_alert_read_ok;

    TEST_ASSERT_TRUE(ts_take_gpio_alert());
    ts_process_alert();

    TEST_ASSERT_EQUAL_UINT32(0, over_calls);
    TEST_ASSERT_EQUAL_UINT32(1, below_calls);
    TEST_ASSERT_FALSE(below_was_in_isr);
}

static void test_ts_invalid_smbus_alert_invokes_no_callback(void) {
    mock_pico_set_in_isr(true);
    captured_ts_irq_cb();
    mock_pico_set_in_isr(false);

    i2c_read_timeout_us_fake.return_val = PICO_ERROR_TIMEOUT;

    TEST_ASSERT_TRUE(ts_take_gpio_alert());
    ts_process_alert();

    TEST_ASSERT_EQUAL_UINT(5, i2c_read_timeout_us_fake.call_count);
    TEST_ASSERT_EQUAL_UINT32(0, over_calls);
    TEST_ASSERT_EQUAL_UINT32(0, below_calls);
}

static void test_ts_init_sign_extends_negative_temperature_setpoints(void) {
    memset(fake_vregs, 0, sizeof(fake_vregs));
    RESET_FAKE(set_virtual_register);
    set_virtual_register_fake.custom_fake = capture_set_vreg;
    conf_get_fake.custom_fake = fake_conf_get_negative;

    ts_init(on_below_temp, on_over_temp);

    int32_t t_low_mc = get_12bits_temperature_mc(
        fake_vregs[I2C_VREG_TMP112_TLOW_MSB],
        fake_vregs[I2C_VREG_TMP112_TLOW_LSB]);
    int32_t t_high_mc = get_12bits_temperature_mc(
        fake_vregs[I2C_VREG_TMP112_THIGH_MSB],
        fake_vregs[I2C_VREG_TMP112_THIGH_LSB]);

    TEST_ASSERT_EQUAL_INT32(-5000, t_low_mc);
    TEST_ASSERT_EQUAL_INT32(-20000, t_high_mc);
}

static void test_on_temp_point_conf_changed_handles_negative_and_positive(void) {
    memset(fake_vregs, 0, sizeof(fake_vregs));
    RESET_FAKE(set_virtual_register);
    set_virtual_register_fake.custom_fake = capture_set_vreg;

    on_temp_point_conf_changed(CONF_BELOW_TEMP_POINT, 0, (uint8_t)(int8_t)-5);
    TEST_ASSERT_EQUAL_INT32(-5000, get_12bits_temperature_mc(
        fake_vregs[I2C_VREG_TMP112_TLOW_MSB],
        fake_vregs[I2C_VREG_TMP112_TLOW_LSB]));

    on_temp_point_conf_changed(CONF_OVER_TEMP_POINT, 0, 45);
    TEST_ASSERT_EQUAL_INT32(45000, get_12bits_temperature_mc(
        fake_vregs[I2C_VREG_TMP112_THIGH_MSB],
        fake_vregs[I2C_VREG_TMP112_THIGH_LSB]));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_ts_gpio_irq_defers_i2c_and_over_temp_callback_out_of_isr);
    RUN_TEST(test_ts_deferred_below_temp_alert_dispatches_below_callback);
    RUN_TEST(test_ts_invalid_smbus_alert_invokes_no_callback);
    RUN_TEST(test_ts_init_sign_extends_negative_temperature_setpoints);
    RUN_TEST(test_on_temp_point_conf_changed_handles_negative_and_positive);
    return UNITY_END();
}
