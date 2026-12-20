#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "mock_pico.h"

#include "bootsel_button.h"

static ioqspi_hw_t fake_ioqspi_hw;
static sio_hw_t fake_sio_hw;
ioqspi_hw_t *const ioqspi_hw = &fake_ioqspi_hw;
sio_hw_t *const sio_hw = &fake_sio_hw;

static uint64_t next_test_base_us = 1000000ULL;
static uint32_t up_count = 0;
static uint32_t down_count = 0;
static uint32_t long_press_count = 0;

static void on_bootsel_up(void) {
    up_count++;
}

static void on_bootsel_down(void) {
    down_count++;
}

static void on_bootsel_long_press(void) {
    long_press_count++;
}

static void set_bootsel_pressed(bool pressed) {
    if (pressed) {
        sio_hw->gpio_hi_in &= ~SIO_GPIO_HI_IN_QSPI_CSN_BITS;
    } else {
        sio_hw->gpio_hi_in |= SIO_GPIO_HI_IN_QSPI_CSN_BITS;
    }
}

void setUp(void) {
    mock_pico_reset();
    memset(&fake_ioqspi_hw, 0, sizeof(fake_ioqspi_hw));
    memset(&fake_sio_hw, 0, sizeof(fake_sio_hw));
    set_bootsel_pressed(false);
    mock_pico_set_time_us(next_test_base_us);

    up_count = 0;
    down_count = 0;
    long_press_count = 0;

    /* Reset static state machine to released before each test */
    check_bootsel_button(NULL, NULL, NULL);
    mock_pico_advance_time_us(BOOTSEL_POLL_INTERVAL_US + 1000u);
    next_test_base_us = mock_pico_get_time_us();
    up_count = 0;
    down_count = 0;
    long_press_count = 0;
}

void tearDown(void) {
    set_bootsel_pressed(false);
    mock_pico_advance_time_us(BOOTSEL_POLL_INTERVAL_US + 1000u);
    check_bootsel_button(NULL, NULL, NULL);
    mock_pico_advance_time_us(BOOTSEL_POLL_INTERVAL_US + 1000u);
    next_test_base_us = mock_pico_get_time_us();
}

static void test_first_poll_released_and_throttling_prevents_excess_irq_masking(void) {
    uint32_t before = mock_pico_get_irq_disable_count();

    /* Released poll must not fire up() */
    check_bootsel_button(on_bootsel_up, on_bootsel_down, on_bootsel_long_press);
    TEST_ASSERT_EQUAL_UINT32(0, up_count);
    TEST_ASSERT_EQUAL_UINT32(0, down_count);
    TEST_ASSERT_EQUAL_UINT32(before + 1, mock_pico_get_irq_disable_count());

    /* Back-to-back calls within 20 ms must be throttled without touching QSPI or IRQs */
    check_bootsel_button(on_bootsel_up, on_bootsel_down, on_bootsel_long_press);
    check_bootsel_button(on_bootsel_up, on_bootsel_down, on_bootsel_long_press);
    mock_pico_advance_time_us(BOOTSEL_POLL_INTERVAL_US - 1u);
    check_bootsel_button(on_bootsel_up, on_bootsel_down, on_bootsel_long_press);
    TEST_ASSERT_EQUAL_UINT32(before + 1, mock_pico_get_irq_disable_count());

    /* Past 20 ms -> next poll runs */
    mock_pico_advance_time_us(1u);
    check_bootsel_button(on_bootsel_up, on_bootsel_down, on_bootsel_long_press);
    TEST_ASSERT_EQUAL_UINT32(before + 2, mock_pico_get_irq_disable_count());
}

static void test_time_based_long_press_and_release(void) {
    /* Press button */
    set_bootsel_pressed(true);
    check_bootsel_button(on_bootsel_up, on_bootsel_down, on_bootsel_long_press);
    TEST_ASSERT_EQUAL_UINT32(1, down_count);
    TEST_ASSERT_EQUAL_UINT32(0, up_count);
    TEST_ASSERT_EQUAL_UINT32(0, long_press_count);

    /* Hold for 2980 ms (< 3000 ms) polling every 20 ms */
    for (uint32_t elapsed = 0; elapsed < 2980; elapsed += 20) {
        mock_pico_advance_time_us(20000u);
        check_bootsel_button(on_bootsel_up, on_bootsel_down, on_bootsel_long_press);
    }
    TEST_ASSERT_EQUAL_UINT32(1, down_count);
    TEST_ASSERT_EQUAL_UINT32(0, long_press_count);

    /* Cross 3000 ms -> long_pressed fires exactly once */
    mock_pico_advance_time_us(20000u);
    check_bootsel_button(on_bootsel_up, on_bootsel_down, on_bootsel_long_press);
    TEST_ASSERT_EQUAL_UINT32(1, long_press_count);

    /* Holding longer must not re-trigger long_pressed */
    mock_pico_advance_time_us(100000u);
    check_bootsel_button(on_bootsel_up, on_bootsel_down, on_bootsel_long_press);
    TEST_ASSERT_EQUAL_UINT32(1, long_press_count);

    /* Release fires up() */
    set_bootsel_pressed(false);
    mock_pico_advance_time_us(20000u);
    check_bootsel_button(on_bootsel_up, on_bootsel_down, on_bootsel_long_press);
    TEST_ASSERT_EQUAL_UINT32(1, up_count);
}

static void test_bootsel_poll_gated_during_active_i2c_transfer(void) {
    uint32_t before = mock_pico_get_irq_disable_count();

    set_bootsel_pressed(true);
    mock_pico_advance_time_us(BOOTSEL_POLL_INTERVAL_US + 1000u);

    /* While an I2C upload/download is active, polling must not disable IRQs or fire callbacks */
    check_bootsel_button_gated(true, on_bootsel_up, on_bootsel_down, on_bootsel_long_press);
    TEST_ASSERT_EQUAL_UINT32(before, mock_pico_get_irq_disable_count());
    TEST_ASSERT_EQUAL_UINT32(0, down_count);
    TEST_ASSERT_EQUAL_UINT32(0, up_count);
    TEST_ASSERT_EQUAL_UINT32(0, long_press_count);

    /* Once the transfer ends, polling resumes immediately */
    check_bootsel_button_gated(false, on_bootsel_up, on_bootsel_down, on_bootsel_long_press);
    TEST_ASSERT_EQUAL_UINT32(before + 1, mock_pico_get_irq_disable_count());
    TEST_ASSERT_EQUAL_UINT32(1, down_count);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_first_poll_released_and_throttling_prevents_excess_irq_masking);
    RUN_TEST(test_time_based_long_press_and_release);
    RUN_TEST(test_bootsel_poll_gated_during_active_i2c_transfer);
    return UNITY_END();
}
