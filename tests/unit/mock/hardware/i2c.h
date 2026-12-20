#ifndef MOCK_HARDWARE_I2C_H
#define MOCK_HARDWARE_I2C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pico/types.h"

typedef struct i2c_inst {
    uint index;
} i2c_inst_t;

typedef struct i2c_hw {
    volatile uint32_t intr_stat;
    volatile uint32_t intr_mask;
    volatile uint32_t clr_tx_abrt;
    volatile uint32_t clr_start_det;
    volatile uint32_t clr_stop_det;
    volatile uint32_t clr_rd_req;
    volatile uint32_t rxflr;
} i2c_hw_t;

#define I2C_IC_INTR_STAT_R_RX_FULL_BITS   (1u << 2)
#define I2C_IC_INTR_STAT_R_RD_REQ_BITS    (1u << 5)
#define I2C_IC_INTR_STAT_R_TX_ABRT_BITS   (1u << 6)
#define I2C_IC_INTR_STAT_R_STOP_DET_BITS  (1u << 9)
#define I2C_IC_INTR_STAT_R_START_DET_BITS (1u << 10)

#define I2C_IC_INTR_MASK_M_RX_FULL_BITS   (1u << 2)
#define I2C_IC_INTR_MASK_M_RD_REQ_BITS    (1u << 5)
#define I2C_IC_INTR_MASK_M_TX_ABRT_BITS   (1u << 6)
#define I2C_IC_INTR_MASK_M_STOP_DET_BITS  (1u << 9)
#define I2C_IC_INTR_MASK_M_START_DET_BITS (1u << 10)

extern i2c_inst_t *const i2c0;
extern i2c_inst_t *const i2c1;

uint i2c_init(i2c_inst_t *i2c, uint baudrate);
void i2c_deinit(i2c_inst_t *i2c);
i2c_inst_t *i2c_get_instance(uint num);
uint i2c_hw_index(i2c_inst_t *i2c);
i2c_hw_t *i2c_get_hw(i2c_inst_t *i2c);
size_t i2c_get_read_available(i2c_inst_t *i2c);
uint8_t i2c_read_byte_raw(i2c_inst_t *i2c);
void i2c_write_byte_raw(i2c_inst_t *i2c, uint8_t value);
int i2c_write_blocking(i2c_inst_t *i2c, uint8_t addr, const uint8_t *src, size_t len, bool nostop);
int i2c_read_blocking(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len, bool nostop);
int i2c_write_timeout_us(i2c_inst_t *i2c, uint8_t addr, const uint8_t *src, size_t len, bool nostop, uint timeout_us);
int i2c_read_timeout_us(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len, bool nostop, uint timeout_us);
void i2c_set_slave_mode(i2c_inst_t *i2c, bool slave, uint8_t addr);

#endif
