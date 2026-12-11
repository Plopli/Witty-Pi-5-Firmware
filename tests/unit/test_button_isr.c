#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "button.h"
#include "gpio.h"
#include "hardware/gpio.h"
#include "log.h"

DEFINE_FFF_GLOBALS;

static gpio_event_callback_t captured_fall_cb = NULL;
static gpio_event_callback_t captured_rise_cb = NULL;

static bool capture_gpio_register_callback(uint8_t gpio, uint32_t event_mask, gpio_event_callback_t callback) {
    if (gpio == GPIO_BUTTON) {
        if (event_mask & GPIO_IRQ_EDGE_FALL) {
            captured_fall_cb = callback;
        }
        if (event_mask & GPIO_IRQ_EDGE_RISE) {
            captured_rise_cb = callback;
        }
    }
    return true;
}

FAKE_VALUE_FUNC(bool, gpio_register_callback, uint8_t, uint32_t, gpio_event_callback_t);

static uint32_t down_calls;
static uint32_t up_calls;
static uint32_t long_press_calls;
static bool down_was_in_isr;
static bool up_was_in_isr;
static bool long_press_was_in_isr;

static void on_button_down(void) {
    down_calls++;
    down_was_in_isr = mock_pico_is_in_isr();
}

static void on_button_up(void) {
    up_calls++;
    up_was_in_isr = mock_pico_is_in_isr();
}

static void on_button_long_press(void) {
    long_press_calls++;
    long_press_was_in_isr = mock_pico_is_in_isr();
}

void debug_log(const char *fmt, ...) {
    (void)fmt;
}

void setUp(void) {
    mock_pico_reset();
    captured_fall_cb = NULL;
    captured_rise_cb = NULL;
    down_calls = 0;
    up_calls = 0;
    long_press_calls = 0;
    down_was_in_isr = false;
    up_was_in_isr = false;
    long_press_was_in_isr = false;

    RESET_FAKE(gpio_register_callback);
    FFF_RESET_HISTORY();

    gpio_register_callback_fake.custom_fake = capture_gpio_register_callback;
    TEST_ASSERT_TRUE(button_init(on_button_down, on_button_up, on_button_long_press));
    TEST_ASSERT_NOT_NULL(captured_fall_cb);
    TEST_ASSERT_NOT_NULL(captured_rise_cb);

    /* Advance past initial 200ms debounce window from t=0. */
    mock_pico_advance_time_us(1000000);
}

void tearDown(void) {
}

static void test_button_click_callbacks_are_deferred_out_of_gpio_isr(void) {
    mock_pico_set_in_isr(true);
    captured_fall_cb();
    mock_pico_set_in_isr(false);

    TEST_ASSERT_EQUAL_UINT32(0, down_calls);
    TEST_ASSERT_EQUAL_UINT32(0, up_calls);
    TEST_ASSERT_TRUE(button_has_pending_event());
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());

    mock_pico_advance_time_us(250000);

    mock_pico_set_in_isr(true);
    captured_rise_cb();
    mock_pico_set_in_isr(false);

    TEST_ASSERT_EQUAL_UINT32(0, down_calls);
    TEST_ASSERT_EQUAL_UINT32(0, up_calls);
    TEST_ASSERT_TRUE(button_has_pending_event());
    TEST_ASSERT_EQUAL_UINT(0, mock_pico_active_alarm_count());

    button_process_task();

    TEST_ASSERT_EQUAL_UINT32(1, down_calls);
    TEST_ASSERT_EQUAL_UINT32(1, up_calls);
    TEST_ASSERT_EQUAL_UINT32(0, long_press_calls);
    TEST_ASSERT_FALSE(down_was_in_isr);
    TEST_ASSERT_FALSE(up_was_in_isr);
    TEST_ASSERT_FALSE(button_has_pending_event());

    /* Second drain is a no-op. */
    button_process_task();
    TEST_ASSERT_EQUAL_UINT32(1, down_calls);
    TEST_ASSERT_EQUAL_UINT32(1, up_calls);
}

static void test_button_long_press_callback_is_deferred_out_of_timer_isr(void) {
    mock_pico_set_in_isr(true);
    captured_fall_cb();
    mock_pico_set_in_isr(false);

    button_process_task();
    TEST_ASSERT_EQUAL_UINT32(1, down_calls);
    TEST_ASSERT_EQUAL_UINT32(0, long_press_calls);
    TEST_ASSERT_FALSE(button_has_pending_event());

    /* Fire 5s long_press_callback inside timer ISR. */
    mock_pico_advance_time_us(5000000);
    TEST_ASSERT_EQUAL_UINT32(0, long_press_calls);
    TEST_ASSERT_TRUE(button_has_pending_event());

    button_process_task();
    TEST_ASSERT_EQUAL_UINT32(1, long_press_calls);
    TEST_ASSERT_FALSE(long_press_was_in_isr);
    TEST_ASSERT_FALSE(button_has_pending_event());
}

static void test_button_debounce_ignores_rapid_presses(void) {
    mock_pico_set_in_isr(true);
    captured_fall_cb();
    mock_pico_set_in_isr(false);
    button_process_task();
    TEST_ASSERT_EQUAL_UINT32(1, down_calls);

    mock_pico_advance_time_us(250000);
    mock_pico_set_in_isr(true);
    captured_rise_cb();
    mock_pico_set_in_isr(false);
    button_process_task();
    TEST_ASSERT_EQUAL_UINT32(1, up_calls);

    /* Second press after 250ms (> 200ms since previous press) is accepted. */
    mock_pico_set_in_isr(true);
    captured_fall_cb();
    mock_pico_set_in_isr(false);
    button_process_task();
    TEST_ASSERT_EQUAL_UINT32(2, down_calls);

    /* Rapid bounce on release within 50ms (< 200ms from previous release). */
    mock_pico_advance_time_us(50000);
    mock_pico_set_in_isr(true);
    captured_rise_cb();
    mock_pico_set_in_isr(false);
    TEST_ASSERT_FALSE(button_has_pending_event());
    button_process_task();
    TEST_ASSERT_EQUAL_UINT32(1, up_calls);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_button_click_callbacks_are_deferred_out_of_gpio_isr);
    RUN_TEST(test_button_long_press_callback_is_deferred_out_of_timer_isr);
    RUN_TEST(test_button_debounce_ignores_rapid_presses);
    return UNITY_END();
}
