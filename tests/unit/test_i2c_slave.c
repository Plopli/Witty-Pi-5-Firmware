#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "mock_pico.h"

#include "hardware/i2c.h"
#include "hardware/irq.h"
#include "pico/i2c_slave.h"
#include "wp5_i2c_slave.h"

/* Declared when compat/pico_i2c_slave/wp5_i2c_slave.c is compiled with WP5_UNIT_TEST */
void wp5_i2c_slave_service_irq(uint i2c_index);

#define TEST_I2C_ADMIN_UPLOAD 0x43u
#define TEST_I2C_FW_ID        0x00u
#define TEST_FW_ID_VALUE      0x55u

typedef struct {
    i2c_slave_event_t events[32];
    size_t event_count;
    int i2c_index;
    int i2c_cached_index;
    uint8_t upload_buf[32];
    size_t upload_len;
} SlaveTrace;

static SlaveTrace trace;

static void test_slave_handler(i2c_inst_t *i2c, i2c_slave_event_t event) {
    if (trace.event_count < sizeof(trace.events) / sizeof(trace.events[0])) {
        trace.events[trace.event_count++] = event;
    }

    switch (event) {
        case I2C_SLAVE_RECEIVE: {
            uint8_t b = i2c_read_byte_raw(i2c);
            if (trace.i2c_index < 0) {
                trace.i2c_index = (int)b;
                trace.i2c_cached_index = (int)b;
            } else {
                if (trace.i2c_index == (int)TEST_I2C_ADMIN_UPLOAD &&
                    trace.upload_len < sizeof(trace.upload_buf)) {
                    trace.upload_buf[trace.upload_len++] = b;
                }
                trace.i2c_cached_index = trace.i2c_index;
                if (trace.i2c_index != (int)TEST_I2C_ADMIN_UPLOAD) {
                    trace.i2c_index = -1;
                }
            }
            break;
        }
        case I2C_SLAVE_REQUEST: {
            int reg = (trace.i2c_index >= 0) ? trace.i2c_index : trace.i2c_cached_index;
            uint8_t val = (reg == (int)TEST_I2C_FW_ID) ? TEST_FW_ID_VALUE : 0x00u;
            i2c_write_byte_raw(i2c, val);
            trace.i2c_cached_index = reg;
            trace.i2c_index = -1;
            break;
        }
        case I2C_SLAVE_FINISH:
            trace.i2c_index = -1;
            break;
        default:
            break;
    }
}

void setUp(void) {
    mock_pico_reset();
    memset(&trace, 0, sizeof(trace));
    trace.i2c_index = -1;
    trace.i2c_cached_index = -1;
    wp5_i2c_slave_init(i2c1, 0x51, test_slave_handler);
}

void tearDown(void) {
    wp5_i2c_slave_deinit(i2c1);
}

static void test_simultaneous_rx_full_and_stop_det_drains_payload_before_finish(void) {
    i2c_hw_t *hw = i2c_get_hw(i2c1);

    /* First IRQ delivers register address 0x43 (transfer now in progress) */
    mock_pico_i2c_push_rx_byte(TEST_I2C_ADMIN_UPLOAD);
    hw->intr_stat = I2C_IC_INTR_STAT_R_RX_FULL_BITS;
    wp5_i2c_slave_service_irq(1u);

    TEST_ASSERT_EQUAL_INT((int)TEST_I2C_ADMIN_UPLOAD, trace.i2c_index);
    TEST_ASSERT_EQUAL_UINT(0u, trace.upload_len);
    TEST_ASSERT_EQUAL_UINT(1u, trace.event_count);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_RECEIVE, trace.events[0]);

    /* Second IRQ has RX_FULL and STOP_DET asserted simultaneously (late ISR).
     * Payload byte '<' MUST be received while i2c_index == 0x43, BEFORE FINISH. */
    mock_pico_i2c_push_rx_byte('<');
    hw->intr_stat = I2C_IC_INTR_STAT_R_RX_FULL_BITS | I2C_IC_INTR_STAT_R_STOP_DET_BITS;
    wp5_i2c_slave_service_irq(1u);

    TEST_ASSERT_EQUAL_UINT(3u, trace.event_count);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_RECEIVE, trace.events[1]);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_FINISH, trace.events[2]);
    TEST_ASSERT_EQUAL_UINT(1u, trace.upload_len);
    TEST_ASSERT_EQUAL_UINT8('<', trace.upload_buf[0]);
    TEST_ASSERT_EQUAL_INT(-1, trace.i2c_index);
}

static void test_start_det_with_rx_full_does_not_wipe_index_on_fresh_write(void) {
    i2c_hw_t *hw = i2c_get_hw(i2c1);

    /* Simulate prior transfer in progress, then a new write arrives with START_DET | RX_FULL */
    mock_pico_i2c_push_rx_byte(TEST_I2C_ADMIN_UPLOAD);
    hw->intr_stat = I2C_IC_INTR_STAT_R_START_DET_BITS | I2C_IC_INTR_STAT_R_RX_FULL_BITS;
    wp5_i2c_slave_service_irq(1u);

    TEST_ASSERT_EQUAL_UINT(1u, trace.event_count);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_RECEIVE, trace.events[0]);
    TEST_ASSERT_EQUAL_INT((int)TEST_I2C_ADMIN_UPLOAD, trace.i2c_index);

    /* Follow-up payload byte arrives with STOP_DET */
    mock_pico_i2c_push_rx_byte('A');
    hw->intr_stat = I2C_IC_INTR_STAT_R_RX_FULL_BITS | I2C_IC_INTR_STAT_R_STOP_DET_BITS;
    wp5_i2c_slave_service_irq(1u);

    TEST_ASSERT_EQUAL_UINT(3u, trace.event_count);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_RECEIVE, trace.events[1]);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_FINISH, trace.events[2]);
    TEST_ASSERT_EQUAL_UINT(1u, trace.upload_len);
    TEST_ASSERT_EQUAL_UINT8('A', trace.upload_buf[0]);
    TEST_ASSERT_EQUAL_INT(-1, trace.i2c_index);
}

static void test_repeated_start_read_split_and_combined_irqs(void) {
    i2c_hw_t *hw = i2c_get_hw(i2c1);

    /* Case 1: split IRQs: RX_FULL [reg] -> START_DET -> RD_REQ -> STOP_DET */
    mock_pico_i2c_push_rx_byte(TEST_I2C_FW_ID);
    hw->intr_stat = I2C_IC_INTR_STAT_R_RX_FULL_BITS;
    wp5_i2c_slave_service_irq(1u);

    hw->intr_stat = I2C_IC_INTR_STAT_R_START_DET_BITS;
    wp5_i2c_slave_service_irq(1u);

    hw->intr_stat = I2C_IC_INTR_STAT_R_RD_REQ_BITS;
    wp5_i2c_slave_service_irq(1u);

    hw->intr_stat = I2C_IC_INTR_STAT_R_STOP_DET_BITS;
    wp5_i2c_slave_service_irq(1u);

    TEST_ASSERT_EQUAL_UINT(1u, mock_pico_i2c_tx_count());
    TEST_ASSERT_EQUAL_HEX8(TEST_FW_ID_VALUE, mock_pico_i2c_pop_tx_byte());
    TEST_ASSERT_EQUAL_INT(-1, trace.i2c_index);

    /* Case 2: combined IRQ: START_DET | RX_FULL | RD_REQ, then STOP_DET */
    trace.event_count = 0;
    trace.i2c_index = -1;
    trace.i2c_cached_index = -1;

    mock_pico_i2c_push_rx_byte(TEST_I2C_FW_ID);
    hw->intr_stat = I2C_IC_INTR_STAT_R_START_DET_BITS |
                    I2C_IC_INTR_STAT_R_RX_FULL_BITS |
                    I2C_IC_INTR_STAT_R_RD_REQ_BITS;
    wp5_i2c_slave_service_irq(1u);

    TEST_ASSERT_EQUAL_UINT(2u, trace.event_count);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_RECEIVE, trace.events[0]);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_REQUEST, trace.events[1]);
    TEST_ASSERT_EQUAL_UINT(1u, mock_pico_i2c_tx_count());
    TEST_ASSERT_EQUAL_HEX8(TEST_FW_ID_VALUE, mock_pico_i2c_pop_tx_byte());

    hw->intr_stat = I2C_IC_INTR_STAT_R_STOP_DET_BITS;
    wp5_i2c_slave_service_irq(1u);
    TEST_ASSERT_EQUAL_INT(-1, trace.i2c_index);
}

static void test_multiple_queued_rx_bytes_drained_before_stop_det(void) {
    i2c_hw_t *hw = i2c_get_hw(i2c1);

    /* 1 register byte + 3 payload bytes queued together with STOP_DET */
    mock_pico_i2c_push_rx_byte(TEST_I2C_ADMIN_UPLOAD);
    mock_pico_i2c_push_rx_byte('X');
    mock_pico_i2c_push_rx_byte('Y');
    mock_pico_i2c_push_rx_byte('Z');

    hw->intr_stat = I2C_IC_INTR_STAT_R_RX_FULL_BITS | I2C_IC_INTR_STAT_R_STOP_DET_BITS;
    wp5_i2c_slave_service_irq(1u);

    TEST_ASSERT_EQUAL_UINT(5u, trace.event_count);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_RECEIVE, trace.events[0]);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_RECEIVE, trace.events[1]);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_RECEIVE, trace.events[2]);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_RECEIVE, trace.events[3]);
    TEST_ASSERT_EQUAL_INT(I2C_SLAVE_FINISH, trace.events[4]);
    TEST_ASSERT_EQUAL_UINT(3u, trace.upload_len);
    TEST_ASSERT_EQUAL_MEMORY("XYZ", trace.upload_buf, 3u);
    TEST_ASSERT_EQUAL_INT(-1, trace.i2c_index);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_simultaneous_rx_full_and_stop_det_drains_payload_before_finish);
    RUN_TEST(test_start_det_with_rx_full_does_not_wipe_index_on_fresh_write);
    RUN_TEST(test_repeated_start_read_split_and_combined_irqs);
    RUN_TEST(test_multiple_queued_rx_bytes_drained_before_stop_det);
    return UNITY_END();
}
