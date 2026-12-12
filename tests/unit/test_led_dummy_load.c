#include <stdbool.h>
#include <stdint.h>

#include "unity.h"
#include "mock_pico.h"

#include "led.h"
#include "dummy_load.h"

void setUp(void) {
    mock_pico_reset();
    led_init();
    dummy_load_init();
}

void tearDown(void) {
}

static void test_control_led_cancels_stale_alarm(void) {
    control_led(true, 100);
    TEST_ASSERT_TRUE(mock_pico_get_gpio_state(GPIO_LED));
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());

    mock_pico_advance_time_us(50000);
    control_led(true, 200);
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());

    /* At t=100ms (old deadline), LED must stay ON because old alarm was cancelled */
    mock_pico_advance_time_us(50000);
    TEST_ASSERT_TRUE(mock_pico_get_gpio_state(GPIO_LED));

    /* At t=250ms (new deadline), LED turns OFF */
    mock_pico_advance_time_us(150000);
    TEST_ASSERT_FALSE(mock_pico_get_gpio_state(GPIO_LED));

    /* duration==0 cancels pending alarm */
    control_led(true, 100);
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());
    control_led(true, 0);
    TEST_ASSERT_EQUAL_UINT(0, mock_pico_active_alarm_count());
    mock_pico_advance_time_us(150000);
    TEST_ASSERT_TRUE(mock_pico_get_gpio_state(GPIO_LED));
}

static void test_dummy_load_control_cancels_stale_alarm(void) {
    dummy_load_control(true, 100);
    TEST_ASSERT_TRUE(mock_pico_get_gpio_state(GPIO_DUMMY_LOAD));
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());

    mock_pico_advance_time_us(50000);
    dummy_load_control(true, 200);
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());

    /* At t=100ms (old deadline), dummy load stays ON */
    mock_pico_advance_time_us(50000);
    TEST_ASSERT_TRUE(mock_pico_get_gpio_state(GPIO_DUMMY_LOAD));

    /* At t=250ms (new deadline), dummy load turns OFF */
    mock_pico_advance_time_us(150000);
    TEST_ASSERT_FALSE(mock_pico_get_gpio_state(GPIO_DUMMY_LOAD));

    /* duration==0 cancels pending alarm */
    dummy_load_control(true, 100);
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());
    dummy_load_control(true, 0);
    TEST_ASSERT_EQUAL_UINT(0, mock_pico_active_alarm_count());
    mock_pico_advance_time_us(150000);
    TEST_ASSERT_TRUE(mock_pico_get_gpio_state(GPIO_DUMMY_LOAD));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_control_led_cancels_stale_alarm);
    RUN_TEST(test_dummy_load_control_cancels_stale_alarm);
    return UNITY_END();
}
