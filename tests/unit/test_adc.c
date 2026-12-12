#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "adc.h"
#include "hardware/adc.h"
#include "hardware/structs/adc.h"

DEFINE_FFF_GLOBALS;

static adc_hw_t fake_adc_hw;
adc_hw_t *const adc_hw = &fake_adc_hw;

FAKE_VOID_FUNC(adc_init);
FAKE_VOID_FUNC(adc_gpio_init, uint);
FAKE_VOID_FUNC(adc_select_input, uint);
FAKE_VOID_FUNC(wp5_adc_convert5_start2, uint8_t *, volatile uint32_t *, volatile uint32_t *, uint16_t *);

static uint16_t fake_samples_15[15];
static size_t convert_call_offset = 0;

static void check_irq_disabled_on_select(uint input) {
    (void)input;
    TEST_ASSERT_TRUE(mock_pico_are_irqs_disabled());
}

static void fake_convert5_and_check_irq(uint8_t *errors,
                                        volatile uint32_t *cs_set_alias,
                                        volatile uint32_t *cs,
                                        uint16_t *samples) {
    (void)cs_set_alias;
    (void)cs;
    TEST_ASSERT_TRUE(mock_pico_are_irqs_disabled());
    for (size_t i = 0; i < 5; i++) {
        errors[i] = 0;
        samples[i] = fake_samples_15[convert_call_offset + i];
    }
    convert_call_offset += 5;
}

void setUp(void) {
    mock_pico_reset();
    memset(&fake_adc_hw, 0, sizeof(fake_adc_hw));
    memset(fake_samples_15, 0, sizeof(fake_samples_15));
    convert_call_offset = 0;

    RESET_FAKE(adc_init);
    RESET_FAKE(adc_gpio_init);
    RESET_FAKE(adc_select_input);
    RESET_FAKE(wp5_adc_convert5_start2);
    FFF_RESET_HISTORY();

    adc_select_input_fake.custom_fake = check_irq_disabled_on_select;
    wp5_adc_convert5_start2_fake.custom_fake = fake_convert5_and_check_irq;
}

void tearDown(void) {
}

static void test_adc_disables_irqs_around_mux_and_conversions(void) {
    for (size_t i = 0; i < 15; i++) {
        fake_samples_15[i] = 1000;
    }

    uint8_t msb = 0;
    uint8_t lsb = 0;
    uint32_t before = mock_pico_get_irq_disable_count();

    TEST_ASSERT_FALSE(mock_pico_are_irqs_disabled());
    TEST_ASSERT_TRUE(read_voltage_mv(1, &msb, &lsb));
    TEST_ASSERT_FALSE(mock_pico_are_irqs_disabled());
    TEST_ASSERT_EQUAL_UINT32(before + 1, mock_pico_get_irq_disable_count());
    TEST_ASSERT_EQUAL_UINT(1, adc_select_input_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(3, wp5_adc_convert5_start2_fake.call_count);

    convert_call_offset = 0;
    before = mock_pico_get_irq_disable_count();
    TEST_ASSERT_TRUE(read_current_ma(3, &msb, &lsb));
    TEST_ASSERT_FALSE(mock_pico_are_irqs_disabled());
    TEST_ASSERT_EQUAL_UINT32(before + 1, mock_pico_get_irq_disable_count());
}

static void test_adc_trimmed_mean9_discards_3_lowest_and_3_highest_and_rounds(void) {
    /* 3 low outliers: 1, 2, 3; 9 middle values summing to 9*1000 + 5 = 9005 (avg 1000.55 -> rounds to 1001); 3 high: 4000, 4050, 4095 */
    uint16_t input[15] = {
        4095, 1000, 2, 1001, 4000,
        1000, 1, 1001, 1000, 4050,
        3, 1001, 1000, 1001, 1001
    };
    memcpy(fake_samples_15, input, sizeof(input));

    uint8_t msb = 0;
    uint8_t lsb = 0;
    TEST_ASSERT_TRUE(read_voltage_mv(0, &msb, &lsb));
    uint16_t mv = (uint16_t)(((uint16_t)msb << 8) | lsb);

    /* Expected rounded ADC count = (9005 + 4) / 9 = 1001; result = (1001 * 580800) >> 16 = 8871 */
    uint32_t expected = ((uint32_t)1001u * 580800u) >> 16;
    TEST_ASSERT_EQUAL_UINT16((uint16_t)expected, mv);
}

static void test_adc_rejects_invalid_channel(void) {
    uint8_t msb = 0;
    uint8_t lsb = 0;

    TEST_ASSERT_FALSE(read_voltage_mv(4, &msb, &lsb));
    TEST_ASSERT_FALSE(read_current_ma(4, &msb, &lsb));
    TEST_ASSERT_EQUAL_UINT(0, adc_select_input_fake.call_count);
    TEST_ASSERT_EQUAL_UINT(0, wp5_adc_convert5_start2_fake.call_count);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_adc_disables_irqs_around_mux_and_conversions);
    RUN_TEST(test_adc_trimmed_mean9_discards_3_lowest_and_3_highest_and_rounds);
    RUN_TEST(test_adc_rejects_invalid_channel);
    return UNITY_END();
}
