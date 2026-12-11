#include <stdbool.h>
#include <stdint.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"
#include "pico/stdlib.h"
#include "hardware/i2c.h"
#include "hardware/powman.h"

DEFINE_FFF_GLOBALS;

FAKE_VALUE_FUNC(int, sample_hook, int, uint8_t);
FAKE_VOID_FUNC(tud_task);

static uint32_t oneshot_calls;
static bool oneshot_was_in_isr;
static uint32_t repeating_calls;

static int64_t oneshot_cb(alarm_id_t id, void *user_data) {
    (void)id;
    uint32_t *tag = (uint32_t *)user_data;
    oneshot_calls++;
    oneshot_was_in_isr = mock_pico_is_in_isr();
    if (tag) {
        (*tag)++;
    }
    return 0;
}

static int64_t repeating_cb(alarm_id_t id, void *user_data) {
    (void)id;
    (void)user_data;
    repeating_calls++;
    return 100000;
}

void setUp(void) {
    mock_pico_reset();
    RESET_FAKE(sample_hook);
    RESET_FAKE(tud_task);
    FFF_RESET_HISTORY();
    oneshot_calls = 0;
    oneshot_was_in_isr = false;
    repeating_calls = 0;
}

void tearDown(void) {
}

static void test_fff_fakes_work(void) {
    sample_hook_fake.return_val = 42;
    TEST_ASSERT_EQUAL_INT(42, sample_hook(7, 0xA5));
    TEST_ASSERT_EQUAL_UINT(1, sample_hook_fake.call_count);
    TEST_ASSERT_EQUAL_INT(7, sample_hook_fake.arg0_val);
    TEST_ASSERT_EQUAL_HEX8(0xA5, sample_hook_fake.arg1_val);

    tud_task();
    TEST_ASSERT_EQUAL_UINT(1, tud_task_fake.call_count);
}

static void test_alarm_scheduler_oneshot_repeating_and_cancel(void) {
    uint32_t user_tag = 0;
    alarm_id_t id1 = add_alarm_in_us(500000, oneshot_cb, &user_tag, true);
    alarm_id_t id2 = add_alarm_in_us(100000, repeating_cb, NULL, true);
    TEST_ASSERT_GREATER_OR_EQUAL_INT32(0, id1);
    TEST_ASSERT_GREATER_OR_EQUAL_INT32(0, id2);
    TEST_ASSERT_EQUAL_UINT(2, mock_pico_active_alarm_count());

    mock_pico_advance_time_us(250000);
    TEST_ASSERT_EQUAL_UINT32(0, oneshot_calls);
    TEST_ASSERT_EQUAL_UINT32(2, repeating_calls);

    TEST_ASSERT_TRUE(cancel_alarm(id2));
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_active_alarm_count());

    mock_pico_advance_time_us(300000);
    TEST_ASSERT_EQUAL_UINT32(1, oneshot_calls);
    TEST_ASSERT_EQUAL_UINT32(1, user_tag);
    TEST_ASSERT_TRUE(oneshot_was_in_isr);
    TEST_ASSERT_FALSE(mock_pico_is_in_isr());
    TEST_ASSERT_EQUAL_UINT32(2, repeating_calls);
    TEST_ASSERT_EQUAL_UINT(0, mock_pico_active_alarm_count());
}

static void test_alarm_pool_exhaustion(void) {
    mock_pico_set_alarm_pool_full(true);
    TEST_ASSERT_EQUAL_INT32(-1, add_alarm_in_us(1000, oneshot_cb, NULL, true));
}

static void test_isr_sleep_guard_and_busy_wait(void) {
    /* Thread mode sleep succeeds and advances time. */
    sleep_us(250);
    TEST_ASSERT_EQUAL_UINT64(250, mock_pico_get_sleep_us_total());
    TEST_ASSERT_EQUAL_UINT32(0, mock_pico_get_sleep_in_isr_count());
    TEST_ASSERT_EQUAL_UINT64(250, time_us_64());

    /* Busy wait inside ISR is permitted and does not count as sleep_in_isr. */
    mock_pico_set_in_isr(true);
    busy_wait_us_32(50);
    TEST_ASSERT_EQUAL_UINT64(50, mock_pico_get_busy_wait_us_total());
    TEST_ASSERT_EQUAL_UINT32(0, mock_pico_get_sleep_in_isr_count());

    /* Disarm fail-fast temporarily to verify sleep_in_isr detection. */
    mock_pico_fail_on_sleep_in_isr(false);
    sleep_us(10);
    sleep_ms(1);
    TEST_ASSERT_EQUAL_UINT32(2, mock_pico_get_sleep_in_isr_count());
    mock_pico_set_in_isr(false);
}

static void test_gpio_powman_and_i2c_fifos(void) {
    gpio_init(12);
    gpio_set_dir(12, GPIO_OUT);
    TEST_ASSERT_FALSE(gpio_get(12));
    gpio_put(12, true);
    TEST_ASSERT_TRUE(gpio_get(12));

    mock_pico_set_powman_ms(12345);
    TEST_ASSERT_EQUAL_UINT64(12345, powman_timer_get_ms());
    powman_hw->scratch[0] = 0xA55A0001u;
    TEST_ASSERT_EQUAL_HEX32(0xA55A0001u, powman_hw->scratch[0]);

    mock_pico_i2c_push_rx_byte(0x10);
    mock_pico_i2c_push_rx_byte(0x55);
    TEST_ASSERT_EQUAL_HEX8(0x10, i2c_read_byte_raw(i2c1));
    TEST_ASSERT_EQUAL_HEX8(0x55, i2c_read_byte_raw(i2c1));

    i2c_write_byte_raw(i2c1, 0xAB);
    TEST_ASSERT_EQUAL_UINT(1, mock_pico_i2c_tx_count());
    TEST_ASSERT_EQUAL_HEX8(0xAB, mock_pico_i2c_pop_tx_byte());
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_fff_fakes_work);
    RUN_TEST(test_alarm_scheduler_oneshot_repeating_and_cancel);
    RUN_TEST(test_alarm_pool_exhaustion);
    RUN_TEST(test_isr_sleep_guard_and_busy_wait);
    RUN_TEST(test_gpio_powman_and_i2c_fifos);
    return UNITY_END();
}
