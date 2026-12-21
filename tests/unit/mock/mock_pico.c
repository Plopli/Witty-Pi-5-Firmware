#include "mock_pico.h"

#include <string.h>

#include "unity.h"
#include "pico/error.h"
#include "pico/stdio.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/irq.h"
#include "hardware/powman.h"
#include "hardware/structs/pads_bank0.h"
#include "hardware/sync.h"
#include "pico/bootrom.h"
#include "bsp/board.h"
#include "tusb.h"

#define MOCK_MAX_ALARMS   64u
#define MOCK_MAX_GPIOS    32u
#define MOCK_I2C_FIFO_CAP 256u

typedef struct {
    bool active;
    alarm_id_t id;
    uint64_t deadline_us;
    alarm_callback_t callback;
    void *user_data;
} mock_alarm_t;

typedef struct {
    uint8_t buf[MOCK_I2C_FIFO_CAP];
    size_t head;
    size_t tail;
    size_t count;
} mock_byte_fifo_t;

static uint64_t mock_time_us = 0;
static uint64_t mock_powman_us = 0;
static bool mock_in_isr = false;
static bool mock_irqs_disabled = false;
static uint32_t mock_irq_disable_count = 0;
static bool mock_fail_sleep_in_isr = true;
static uint32_t mock_sleep_in_isr_count = 0;
static uint64_t mock_sleep_us_total = 0;
static uint64_t mock_busy_wait_us_total = 0;

static mock_alarm_t mock_alarms[MOCK_MAX_ALARMS];
static alarm_id_t mock_next_alarm_id = 1;
static bool mock_alarm_pool_full = false;
static bool mock_alarm_return_zero = false;
static bool mock_last_alarm_added_with_irqs_disabled = false;

static bool mock_gpio_state[MOCK_MAX_GPIOS];
static gpio_irq_callback_t mock_gpio_irq_cb = NULL;

static powman_hw_t mock_powman_hw_storage;
powman_hw_t *const powman_hw = &mock_powman_hw_storage;
static int mock_powman_power_state_rc = PICO_OK;
static bool mock_powman_configure_valid = true;

static i2c_inst_t mock_i2c0_inst = {.index = 0};
static i2c_inst_t mock_i2c1_inst = {.index = 1};
i2c_inst_t *const i2c0 = &mock_i2c0_inst;
i2c_inst_t *const i2c1 = &mock_i2c1_inst;

static i2c_hw_t mock_i2c_hw[2];

static mock_byte_fifo_t mock_i2c_rx_fifo;
static mock_byte_fifo_t mock_i2c_tx_fifo;

static void fifo_reset(mock_byte_fifo_t *fifo) {
    memset(fifo, 0, sizeof(*fifo));
}

static void fifo_push(mock_byte_fifo_t *fifo, uint8_t byte) {
    if (fifo->count < MOCK_I2C_FIFO_CAP) {
        fifo->buf[fifo->tail] = byte;
        fifo->tail = (fifo->tail + 1u) % MOCK_I2C_FIFO_CAP;
        fifo->count++;
    }
}

static uint8_t fifo_pop(mock_byte_fifo_t *fifo) {
    if (fifo->count == 0u) {
        return 0u;
    }
    uint8_t byte = fifo->buf[fifo->head];
    fifo->head = (fifo->head + 1u) % MOCK_I2C_FIFO_CAP;
    fifo->count--;
    return byte;
}

void mock_pico_reset(void) {
    mock_time_us = 0;
    mock_powman_us = 0;
    mock_in_isr = false;
    mock_irqs_disabled = false;
    mock_irq_disable_count = 0;
    mock_fail_sleep_in_isr = true;
    mock_sleep_in_isr_count = 0;
    mock_sleep_us_total = 0;
    mock_busy_wait_us_total = 0;

    memset(mock_alarms, 0, sizeof(mock_alarms));
    mock_next_alarm_id = 1;
    mock_alarm_pool_full = false;
    mock_alarm_return_zero = false;
    mock_last_alarm_added_with_irqs_disabled = false;

    memset(mock_gpio_state, 0, sizeof(mock_gpio_state));
    mock_gpio_irq_cb = NULL;

    memset(&mock_powman_hw_storage, 0, sizeof(mock_powman_hw_storage));
    mock_powman_power_state_rc = PICO_OK;
    mock_powman_configure_valid = true;

    memset(mock_i2c_hw, 0, sizeof(mock_i2c_hw));
    fifo_reset(&mock_i2c_rx_fifo);
    fifo_reset(&mock_i2c_tx_fifo);
}

void mock_pico_set_in_isr(bool in_isr) {
    mock_in_isr = in_isr;
}

bool mock_pico_is_in_isr(void) {
    return mock_in_isr;
}

bool mock_pico_are_irqs_disabled(void) {
    return mock_irqs_disabled;
}

uint32_t mock_pico_get_irq_disable_count(void) {
    return mock_irq_disable_count;
}

void mock_pico_fail_on_sleep_in_isr(bool enabled) {
    mock_fail_sleep_in_isr = enabled;
}

uint32_t mock_pico_get_sleep_in_isr_count(void) {
    return mock_sleep_in_isr_count;
}

uint64_t mock_pico_get_sleep_us_total(void) {
    return mock_sleep_us_total;
}

uint64_t mock_pico_get_busy_wait_us_total(void) {
    return mock_busy_wait_us_total;
}

void mock_pico_set_time_us(uint64_t time_us) {
    mock_time_us = time_us;
}

uint64_t mock_pico_get_time_us(void) {
    return mock_time_us;
}

static int find_earliest_due_alarm(uint64_t up_to_us) {
    int best_idx = -1;
    for (size_t i = 0; i < MOCK_MAX_ALARMS; ++i) {
        if (!mock_alarms[i].active) {
            continue;
        }
        if (mock_alarms[i].deadline_us <= up_to_us) {
            if (best_idx < 0 ||
                mock_alarms[i].deadline_us < mock_alarms[best_idx].deadline_us ||
                (mock_alarms[i].deadline_us == mock_alarms[best_idx].deadline_us &&
                 mock_alarms[i].id < mock_alarms[best_idx].id)) {
                best_idx = (int)i;
            }
        }
    }
    return best_idx;
}

static void reschedule_alarm(alarm_id_t id, uint64_t deadline_us,
                             alarm_callback_t cb, void *user_data) {
    for (size_t i = 0; i < MOCK_MAX_ALARMS; ++i) {
        if (!mock_alarms[i].active) {
            mock_alarms[i] = (mock_alarm_t){
                .active = true,
                .id = id,
                .deadline_us = deadline_us,
                .callback = cb,
                .user_data = user_data,
            };
            return;
        }
    }
}

void mock_pico_advance_time_us(uint64_t delta_us) {
    uint64_t start_us = mock_time_us;
    uint64_t target_us = start_us + delta_us;

    while (true) {
        int idx = find_earliest_due_alarm(target_us);
        if (idx < 0) {
            break;
        }

        mock_alarm_t fired = mock_alarms[idx];
        mock_alarms[idx].active = false;

        if (fired.deadline_us > mock_time_us) {
            uint64_t step = fired.deadline_us - mock_time_us;
            mock_time_us = fired.deadline_us;
            mock_powman_us += step;
        }

        bool prev_isr = mock_in_isr;
        mock_in_isr = true;
        int64_t next_delay = fired.callback(fired.id, fired.user_data);
        mock_in_isr = prev_isr;

        if (next_delay > 0) {
            reschedule_alarm(fired.id, mock_time_us + (uint64_t)next_delay,
                             fired.callback, fired.user_data);
        } else if (next_delay < 0) {
            reschedule_alarm(fired.id, fired.deadline_us + (uint64_t)(-next_delay),
                             fired.callback, fired.user_data);
        }
    }

    if (target_us > mock_time_us) {
        uint64_t rem = target_us - mock_time_us;
        mock_time_us = target_us;
        mock_powman_us += rem;
    }
}

void mock_pico_set_alarm_pool_full(bool full) {
    mock_alarm_pool_full = full;
}

void mock_pico_set_alarm_return_zero(bool enabled) {
    mock_alarm_return_zero = enabled;
}

bool mock_pico_last_alarm_added_with_irqs_disabled(void) {
    return mock_last_alarm_added_with_irqs_disabled;
}

size_t mock_pico_active_alarm_count(void) {
    size_t count = 0;
    for (size_t i = 0; i < MOCK_MAX_ALARMS; ++i) {
        if (mock_alarms[i].active) {
            count++;
        }
    }
    return count;
}

void mock_pico_set_gpio_state(uint gpio, bool value) {
    if (gpio < MOCK_MAX_GPIOS) {
        mock_gpio_state[gpio] = value;
    }
}

bool mock_pico_get_gpio_state(uint gpio) {
    if (gpio < MOCK_MAX_GPIOS) {
        return mock_gpio_state[gpio];
    }
    return false;
}

void mock_pico_set_powman_ms(uint64_t time_ms) {
    mock_powman_us = time_ms * 1000u;
}

uint64_t mock_pico_get_powman_ms(void) {
    return mock_powman_us / 1000u;
}

void mock_pico_set_powman_set_power_state_rc(int rc) {
    mock_powman_power_state_rc = rc;
}

void mock_pico_set_powman_configure_valid(bool valid) {
    mock_powman_configure_valid = valid;
}

void mock_pico_i2c_push_rx_byte(uint8_t byte) {
    fifo_push(&mock_i2c_rx_fifo, byte);
}

size_t mock_pico_i2c_tx_count(void) {
    return mock_i2c_tx_fifo.count;
}

uint8_t mock_pico_i2c_pop_tx_byte(void) {
    return fifo_pop(&mock_i2c_tx_fifo);
}

/* --- Pico SDK time / timer implementations --- */

uint64_t time_us_64(void) {
    return mock_time_us;
}

void busy_wait_us(uint64_t delay_us) {
    mock_busy_wait_us_total += delay_us;
    mock_time_us += delay_us;
    mock_powman_us += delay_us;
}

void busy_wait_us_32(uint32_t delay_us) {
    busy_wait_us((uint64_t)delay_us);
}

void busy_wait_ms(uint32_t delay_ms) {
    busy_wait_us((uint64_t)delay_ms * 1000u);
}

absolute_time_t get_absolute_time(void) {
    return (absolute_time_t){._private_us_since_boot = mock_time_us};
}

uint64_t to_us_since_boot(absolute_time_t t) {
    return t._private_us_since_boot;
}

uint32_t to_ms_since_boot(absolute_time_t t) {
    return (uint32_t)(t._private_us_since_boot / 1000u);
}

absolute_time_t from_us_since_boot(uint64_t us_since_boot) {
    return (absolute_time_t){._private_us_since_boot = us_since_boot};
}

absolute_time_t make_timeout_time_us(uint64_t us) {
    return (absolute_time_t){._private_us_since_boot = mock_time_us + us};
}

absolute_time_t make_timeout_time_ms(uint32_t ms) {
    return make_timeout_time_us((uint64_t)ms * 1000u);
}

bool time_reached(absolute_time_t t) {
    return mock_time_us >= t._private_us_since_boot;
}

int64_t absolute_time_diff_us(absolute_time_t from, absolute_time_t to) {
    return (int64_t)(to._private_us_since_boot - from._private_us_since_boot);
}

static void check_sleep_isr_guard(void) {
    if (mock_in_isr) {
        mock_sleep_in_isr_count++;
        if (mock_fail_sleep_in_isr) {
            TEST_FAIL_MESSAGE("sleep_*() called inside interrupt handler");
        }
    }
}

void sleep_until(absolute_time_t target) {
    check_sleep_isr_guard();
    if (target._private_us_since_boot > mock_time_us) {
        uint64_t delta = target._private_us_since_boot - mock_time_us;
        mock_sleep_us_total += delta;
        if (mock_in_isr) {
            mock_time_us += delta;
            mock_powman_us += delta;
        } else {
            mock_pico_advance_time_us(delta);
        }
    }
}

void sleep_us(uint64_t us) {
    check_sleep_isr_guard();
    mock_sleep_us_total += us;
    if (mock_in_isr) {
        mock_time_us += us;
        mock_powman_us += us;
    } else {
        mock_pico_advance_time_us(us);
    }
}

void sleep_ms(uint32_t ms) {
    sleep_us((uint64_t)ms * 1000u);
}

alarm_id_t add_alarm_in_us(uint64_t us, alarm_callback_t callback, void *user_data, bool fire_if_past) {
    (void)fire_if_past;
    mock_last_alarm_added_with_irqs_disabled = mock_irqs_disabled;
    if (!callback || mock_alarm_pool_full) {
        return -1;
    }
    if (mock_alarm_return_zero) {
        return 0;
    }
    for (size_t i = 0; i < MOCK_MAX_ALARMS; ++i) {
        if (!mock_alarms[i].active) {
            alarm_id_t id = mock_next_alarm_id++;
            mock_alarms[i] = (mock_alarm_t){
                .active = true,
                .id = id,
                .deadline_us = mock_time_us + us,
                .callback = callback,
                .user_data = user_data,
            };
            return id;
        }
    }
    return -1;
}

alarm_id_t add_alarm_in_ms(uint32_t ms, alarm_callback_t callback, void *user_data, bool fire_if_past) {
    return add_alarm_in_us((uint64_t)ms * 1000u, callback, user_data, fire_if_past);
}

bool cancel_alarm(alarm_id_t id) {
    if (id < 0) {
        return false;
    }
    for (size_t i = 0; i < MOCK_MAX_ALARMS; ++i) {
        if (mock_alarms[i].active && mock_alarms[i].id == id) {
            mock_alarms[i].active = false;
            return true;
        }
    }
    return false;
}

/* --- GPIO implementations --- */

void gpio_init(uint gpio) {
    if (gpio < MOCK_MAX_GPIOS) {
        mock_gpio_state[gpio] = false;
    }
}

void gpio_set_dir(uint gpio, bool out) {
    (void)gpio;
    (void)out;
}

void gpio_put(uint gpio, bool value) {
    mock_pico_set_gpio_state(gpio, value);
}

bool gpio_get(uint gpio) {
    return mock_pico_get_gpio_state(gpio);
}

bool gpio_get_out_level(uint gpio) {
    return mock_pico_get_gpio_state(gpio);
}

void gpio_pull_up(uint gpio) {
    (void)gpio;
}

void gpio_disable_pulls(uint gpio) {
    (void)gpio;
}

void gpio_set_input_enabled(uint gpio, bool enabled) {
    (void)gpio;
    (void)enabled;
}

void gpio_set_function(uint gpio, enum gpio_function_rp2350 fn) {
    (void)gpio;
    (void)fn;
}

void gpio_set_irq_callback(gpio_irq_callback_t callback) {
    mock_gpio_irq_cb = callback;
}

void gpio_set_irq_enabled(uint gpio, uint32_t event_mask, bool enabled) {
    (void)gpio;
    (void)event_mask;
    (void)enabled;
}

/* --- Sync implementations --- */

uint32_t save_and_disable_interrupts(void) {
    uint32_t prev = mock_irqs_disabled ? 1u : 0u;
    mock_irqs_disabled = true;
    mock_irq_disable_count++;
    return prev;
}

void restore_interrupts(uint32_t status) {
    mock_irqs_disabled = (status != 0u);
}

void __dmb(void) {
}

void __dsb(void) {
}

void __wfi(void) {
}

void tight_loop_contents(void) {
}

/* --- POWMAN implementations --- */

void powman_timer_start(void) {
}

uint64_t powman_timer_get_ms(void) {
    return mock_powman_us / 1000u;
}

void powman_timer_set_ms(uint64_t time_ms) {
    mock_powman_us = time_ms * 1000u;
}

void powman_set_debug_power_request_ignored(bool ignored) {
    (void)ignored;
}

powman_power_state powman_power_state_with_domain_on(powman_power_state state, uint domain) {
    return state | (1u << domain);
}

void powman_enable_gpio_wakeup(uint gpio_wakeup_num, uint gpio, bool edge, bool high) {
    (void)gpio_wakeup_num;
    (void)gpio;
    (void)edge;
    (void)high;
}

void powman_enable_alarm_wakeup_at_ms(uint64_t alarm_time_ms) {
    (void)alarm_time_ms;
}

bool powman_configure_wakeup_state(powman_power_state sleep_state, powman_power_state wakeup_state) {
    (void)sleep_state;
    (void)wakeup_state;
    return mock_powman_configure_valid;
}

int powman_set_power_state(powman_power_state state) {
    (void)state;
    return mock_powman_power_state_rc;
}

/* --- I2C implementations --- */

uint i2c_init(i2c_inst_t *i2c, uint baudrate) {
    (void)i2c;
    return baudrate;
}

void i2c_deinit(i2c_inst_t *i2c) {
    (void)i2c;
}

__attribute__((weak))
i2c_inst_t *i2c_get_instance(uint num) {
    return (num == 0u) ? i2c0 : i2c1;
}

__attribute__((weak))
uint i2c_hw_index(i2c_inst_t *i2c) {
    return i2c ? i2c->index : 0u;
}

__attribute__((weak))
i2c_hw_t *i2c_get_hw(i2c_inst_t *i2c) {
    uint idx = i2c ? i2c->index : 0u;
    if (idx > 1u) {
        idx = 1u;
    }
    return &mock_i2c_hw[idx];
}

__attribute__((weak))
size_t i2c_get_read_available(i2c_inst_t *i2c) {
    (void)i2c;
    return mock_i2c_rx_fifo.count;
}

__attribute__((weak)) uint __get_current_exception(void) { return VTABLE_FIRST_IRQ + I2C1_IRQ; }
__attribute__((weak)) void irq_set_enabled(uint num, bool enabled) { (void)num; (void)enabled; }
__attribute__((weak)) void irq_set_exclusive_handler(uint num, irq_handler_t handler) { (void)num; (void)handler; }
__attribute__((weak)) void irq_remove_handler(uint num, irq_handler_t handler) { (void)num; (void)handler; }
__attribute__((weak)) void irq_clear(uint int_num) { (void)int_num; }

uint8_t i2c_read_byte_raw(i2c_inst_t *i2c) {
    (void)i2c;
    return fifo_pop(&mock_i2c_rx_fifo);
}

void i2c_write_byte_raw(i2c_inst_t *i2c, uint8_t value) {
    (void)i2c;
    fifo_push(&mock_i2c_tx_fifo, value);
}

void i2c_set_slave_mode(i2c_inst_t *i2c, bool slave, uint8_t addr) {
    (void)i2c;
    (void)slave;
    (void)addr;
}

__attribute__((weak))
int i2c_write_blocking(i2c_inst_t *i2c, uint8_t addr, const uint8_t *src, size_t len, bool nostop) {
    (void)i2c;
    (void)addr;
    (void)src;
    (void)nostop;
    return (int)len;
}

__attribute__((weak))
int i2c_read_blocking(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len, bool nostop) {
    (void)i2c;
    (void)addr;
    (void)nostop;
    if (dst && len > 0) {
        memset(dst, 0, len);
    }
    return (int)len;
}

__attribute__((weak))
int i2c_write_timeout_us(i2c_inst_t *i2c, uint8_t addr, const uint8_t *src, size_t len, bool nostop, uint timeout_us) {
    (void)timeout_us;
    return i2c_write_blocking(i2c, addr, src, len, nostop);
}

__attribute__((weak))
int i2c_read_timeout_us(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len, bool nostop, uint timeout_us) {
    (void)timeout_us;
    return i2c_read_blocking(i2c, addr, dst, len, nostop);
}

/* --- Optional weak USB / stdio / board stubs --- */

stdio_driver_t stdio_usb = {.dummy = 0};

__attribute__((weak)) void stdio_init_all(void) {}
__attribute__((weak)) void stdio_deinit_all(void) {}
__attribute__((weak)) void stdio_flush(void) {}
__attribute__((weak)) void stdio_set_driver_enabled(stdio_driver_t *driver, bool enabled) {
    (void)driver;
    (void)enabled;
}
__attribute__((weak)) void board_init(void) {}
__attribute__((weak)) bool tud_init(uint8_t rhport) { (void)rhport; return true; }
__attribute__((weak)) void tud_task(void) {}
__attribute__((weak)) bool tud_connect(void) { return true; }
__attribute__((weak)) bool tud_disconnect(void) { return true; }
__attribute__((weak)) bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject) {
    (void)lun;
    (void)power_condition;
    (void)start;
    (void)load_eject;
    return true;
}
__attribute__((weak)) bool tud_msc_set_sense(uint8_t lun, uint8_t sense_key, uint8_t add_sense_code, uint8_t add_sense_qualifier) {
    (void)lun;
    (void)sense_key;
    (void)add_sense_code;
    (void)add_sense_qualifier;
    return true;
}

__attribute__((weak)) void watchdog_enable(uint32_t delay_ms, bool pause_on_debug) {
    (void)delay_ms;
    (void)pause_on_debug;
}
__attribute__((weak)) void watchdog_update(void) {}
__attribute__((weak)) void watchdog_disable(void) {}
__attribute__((weak)) bool watchdog_caused_reboot(void) { return false; }

__attribute__((weak)) void mock_on_hw_clear_bits(volatile uint32_t *addr, uint32_t mask) {
    (void)addr;
    (void)mask;
}

__attribute__((weak)) int rom_get_boot_info(boot_info_t *info) {
    (void)info;
    return 0;
}

__attribute__((weak)) int rom_reboot(uint32_t flags, uint32_t delay_ms, uint32_t p0, uint32_t p1) {
    (void)flags;
    (void)delay_ms;
    (void)p0;
    (void)p1;
    return 0;
}

__attribute__((weak)) int rom_explicit_buy(uint8_t *buffer, uint32_t buffer_size) {
    (void)buffer;
    (void)buffer_size;
    return 0;
}

__attribute__((weak)) int rom_get_partition_table_info(uint32_t *out_buffer, uint32_t out_buffer_word_size, uint32_t partition_and_flags) {
    (void)out_buffer;
    (void)out_buffer_word_size;
    (void)partition_and_flags;
    return BOOTROM_ERROR_NOT_FOUND;
}

__attribute__((weak)) int rom_get_b_partition(uint32_t pi_a) {
    (void)pi_a;
    return BOOTROM_ERROR_NOT_FOUND;
}
