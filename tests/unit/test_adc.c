#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "fff.h"
#include "mock_pico.h"

#include "adc.h"
#include "conf.h"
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

static int8_t fake_adj_vusb = 0;
static int8_t fake_adj_vin = 0;
static int8_t fake_adj_vout = 0;
static int8_t fake_adj_iout = 0;

uint8_t conf_get(const char *key) {
    if (strcmp(key, CONF_ADJ_VUSB) == 0) return (uint8_t)fake_adj_vusb;
    if (strcmp(key, CONF_ADJ_VIN) == 0) return (uint8_t)fake_adj_vin;
    if (strcmp(key, CONF_ADJ_VOUT) == 0) return (uint8_t)fake_adj_vout;
    if (strcmp(key, CONF_ADJ_IOUT) == 0) return (uint8_t)fake_adj_iout;
    return 0;
}

static void fill_samples(uint16_t val) {
    for (size_t i = 0; i < 15; i++) {
        fake_samples_15[i] = val;
    }
    convert_call_offset = 0;
}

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
    fake_adj_vusb = 0;
    fake_adj_vin = 0;
    fake_adj_vout = 0;
    fake_adj_iout = 0;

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
    fake_adj_vusb = 0;
    fake_adj_vin = 0;
    fake_adj_vout = 0;
    fake_adj_iout = 0;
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

static void test_adc_zero_offsets_leave_readings_unchanged(void) {
    fill_samples(1000);
    uint8_t msb = 0, lsb = 0;
    uint32_t expected_mv = ((uint32_t)1000u * 580800u) >> 16;
    uint32_t expected_ma = ((uint32_t)1000u * 844800u) >> 19;

    TEST_ASSERT_TRUE(read_voltage_mv(0, &msb, &lsb));
    TEST_ASSERT_EQUAL_UINT16((uint16_t)expected_mv, (uint16_t)(((uint16_t)msb << 8) | lsb));

    convert_call_offset = 0;
    TEST_ASSERT_TRUE(read_current_ma(3, &msb, &lsb));
    TEST_ASSERT_EQUAL_UINT16((uint16_t)expected_ma, (uint16_t)(((uint16_t)msb << 8) | lsb));
}

static void test_adc_voltage_offsets_apply_10mv_per_lsb(void) {
    uint16_t base_mv = (uint16_t)(((uint32_t)1000u * 580800u) >> 16);
    uint8_t msb = 0, lsb = 0;

    fake_adj_vusb = 25;   /* +250 mV */
    fake_adj_vin = -12;   /* -120 mV */
    fake_adj_vout = 127;  /* +1270 mV */

    fill_samples(1000);
    TEST_ASSERT_TRUE(read_voltage_mv(0, &msb, &lsb));
    TEST_ASSERT_EQUAL_UINT16(base_mv + 250u, (uint16_t)(((uint16_t)msb << 8) | lsb));

    fill_samples(1000);
    TEST_ASSERT_TRUE(read_voltage_mv(1, &msb, &lsb));
    TEST_ASSERT_EQUAL_UINT16(base_mv - 120u, (uint16_t)(((uint16_t)msb << 8) | lsb));

    fill_samples(1000);
    TEST_ASSERT_TRUE(read_voltage_mv(2, &msb, &lsb));
    TEST_ASSERT_EQUAL_UINT16(base_mv + 1270u, (uint16_t)(((uint16_t)msb << 8) | lsb));
}

static void test_adc_current_offsets_apply_1ma_per_lsb(void) {
    uint16_t base_ma = (uint16_t)(((uint32_t)1000u * 844800u) >> 19);
    uint8_t msb = 0, lsb = 0;

    fake_adj_iout = 45;
    fill_samples(1000);
    TEST_ASSERT_TRUE(read_current_ma(3, &msb, &lsb));
    TEST_ASSERT_EQUAL_UINT16(base_ma + 45u, (uint16_t)(((uint16_t)msb << 8) | lsb));

    fake_adj_iout = -127;
    fill_samples(1000);
    TEST_ASSERT_TRUE(read_current_ma(3, &msb, &lsb));
    TEST_ASSERT_EQUAL_UINT16(base_ma - 127u, (uint16_t)(((uint16_t)msb << 8) | lsb));
}

static void test_adc_clamps_negative_underflow_to_zero(void) {
    uint8_t msb = 0xFF, lsb = 0xFF;

    fake_adj_vin = -100; /* -1000 mV on raw 10 (~88 mV) -> 0 */
    fill_samples(10);
    TEST_ASSERT_TRUE(read_voltage_mv(1, &msb, &lsb));
    TEST_ASSERT_EQUAL_UINT16(0u, (uint16_t)(((uint16_t)msb << 8) | lsb));

    msb = 0xFF; lsb = 0xFF;
    fake_adj_iout = -50; /* -50 mA on raw 5 (~8 mA) -> 0 */
    fill_samples(5);
    TEST_ASSERT_TRUE(read_current_ma(3, &msb, &lsb));
    TEST_ASSERT_EQUAL_UINT16(0u, (uint16_t)(((uint16_t)msb << 8) | lsb));
}

static void test_adc_clamps_upper_bound_to_32767(void) {
    uint8_t msb = 0, lsb = 0;

    /* Raw 4095 on voltage channel is ~36291 mV; with +1270 mV must clamp to 32767 (0x7FFF) */
    fake_adj_vout = 127;
    fill_samples(4095);
    TEST_ASSERT_TRUE(read_voltage_mv(2, &msb, &lsb));
    TEST_ASSERT_EQUAL_HEX8(0x7Fu, msb);
    TEST_ASSERT_EQUAL_HEX8(0xFFu, lsb);

    /* Raw 3690 (~32699 mV) + 100 mV = 32799 -> clamps to 32767 */
    fake_adj_vusb = 10;
    fill_samples(3690);
    TEST_ASSERT_TRUE(read_voltage_mv(0, &msb, &lsb));
    TEST_ASSERT_EQUAL_UINT16(32767u, (uint16_t)(((uint16_t)msb << 8) | lsb));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_adc_disables_irqs_around_mux_and_conversions);
    RUN_TEST(test_adc_trimmed_mean9_discards_3_lowest_and_3_highest_and_rounds);
    RUN_TEST(test_adc_rejects_invalid_channel);
    RUN_TEST(test_adc_zero_offsets_leave_readings_unchanged);
    RUN_TEST(test_adc_voltage_offsets_apply_10mv_per_lsb);
    RUN_TEST(test_adc_current_offsets_apply_1ma_per_lsb);
    RUN_TEST(test_adc_clamps_negative_underflow_to_zero);
    RUN_TEST(test_adc_clamps_upper_bound_to_32767);
    return UNITY_END();
}
