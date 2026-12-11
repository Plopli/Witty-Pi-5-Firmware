#ifndef MOCK_PICO_I2C_SLAVE_H
#define MOCK_PICO_I2C_SLAVE_H

#include "hardware/i2c.h"

typedef enum i2c_slave_event_t {
    I2C_SLAVE_RECEIVE,
    I2C_SLAVE_REQUEST,
    I2C_SLAVE_FINISH,
} i2c_slave_event_t;

typedef void (*i2c_slave_handler_t)(i2c_inst_t *i2c, i2c_slave_event_t event);

#endif
