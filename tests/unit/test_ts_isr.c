#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>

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
FAKE_VALUE_FUNC(int, i2c_read_blocking, i2c_inst_t *, uint8_t, uint8_t *, size_t, bool);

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

static int mock_smbus_alert_read_ok(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len, bool nostop) {
    (void)i2c;
    (void)addr;
    (void)nostop;
    TEST_ASSERT_TRUE(mock_pico_are_irqs_disabled());
    TEST_ASSERT_EQUAL_UINT(1, len);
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
    RESET_FAKE(i2c_read_blocking);
    FFF_RESET_HISTORY();

    gpio_register_callback_fake.custom_fake = capture_gpio_register_callback;
    set_virtual_register_fake.return_val = 1;
    register_item_changed_callback_fake.return_val = true;

    ts_init(on_below_temp, on_over_temp);
    TEST_ASSERT_NOT_NULL(captured_ts_irq_cb);

    RESET_FAKE(get_virtual_register);
    RESET_FAKE(set_virtual_register);
    RESET_FAKE(i2c_read_blocking);
}

void tearDown(void) {
}

static void test_ts_gpio_irq_defers_i2c_and_over_temp_callback_out_of_isr(void) {
    mock_pico_set_in_isr(true);
    captured_ts_irq_cb();
    mock_pico_set_in_isr(false);

    TEST_ASSERT_EQUAL_UINT(0, i2c_read_blocking_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, get_virtual_register_fake.call_count);
    TEST_ASSERT_EQUAL_UINT32(0, over_calls);
    TEST_ASSERT_EQUAL_UINT32(0, below_calls);
    TEST_ASSERT_TRUE(ts_has_pending_alert());

    fake_alert_byte = (TMP112_ADDRESS << 1) | 0u; /* over-temperature alert */
    i2c_read_blocking_fake.custom_fake = mock_smbus_alert_read_ok;

    TEST_ASSERT_TRUE(ts_take_gpio_alert());
    TEST_ASSERT_FALSE(ts_has_pending_alert());
    ts_process_alert();

    TEST_ASSERT_EQUAL_UINT(1, i2c_read_blocking_fake.call_count);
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
    i2c_read_blocking_fake.custom_fake = mock_smbus_alert_read_ok;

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

    i2c_read_blocking_fake.return_val = PICO_ERROR_GENERIC;

    TEST_ASSERT_TRUE(ts_take_gpio_alert());
    ts_process_alert();

    TEST_ASSERT_EQUAL_UINT(5, i2c_read_blocking_fake.call_count);
    TEST_ASSERT_EQUAL_UINT32(0, over_calls);
    TEST_ASSERT_EQUAL_UINT32(0, below_calls);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_ts_gpio_irq_defers_i2c_and_over_temp_callback_out_of_isr);
    RUN_TEST(test_ts_deferred_below_temp_alert_dispatches_below_callback);
    RUN_TEST(test_ts_invalid_smbus_alert_invokes_no_callback);
    return UNITY_END();
}
