#include <hardware/gpio.h>
#include <hardware/sync.h>
#include <pico/time.h>

#include "dummy_load.h"

static alarm_id_t dummy_load_alarm_id = -1;


/**
 * Initialize the dummy load controller
 */ 
void dummy_load_init(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    alarm_id_t old_id = dummy_load_alarm_id;
    dummy_load_alarm_id = -1;
    restore_interrupts(irq_state);

    if (old_id >= 0) {
        cancel_alarm(old_id);
    }
    gpio_init(GPIO_DUMMY_LOAD);
    gpio_set_dir(GPIO_DUMMY_LOAD, GPIO_OUT);
    gpio_put(GPIO_DUMMY_LOAD, false);
}


// Callback for turnning on the dummy load
int64_t dummy_load_on_callback(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (dummy_load_alarm_id == id) {
        dummy_load_alarm_id = -1;
    }
    gpio_put(GPIO_DUMMY_LOAD, true);
    return 0;
}


// Callback for turnning off the dummy load
int64_t dummy_load_off_callback(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (dummy_load_alarm_id == id) {
        dummy_load_alarm_id = -1;
    }
    gpio_put(GPIO_DUMMY_LOAD, false);
    return 0;
}


/**
 * Control the dummy load
 *
 * @param on Set true/false to turn on/off dummy load
 * @param duration Duration (in ms) before toggling the dummy load state, 0 means no toggle
 */   
void dummy_load_control(bool on, int duration) {
    uint32_t irq_state = save_and_disable_interrupts();
    alarm_id_t old_id = dummy_load_alarm_id;
    dummy_load_alarm_id = -1;
    restore_interrupts(irq_state);

    if (old_id >= 0) {
        cancel_alarm(old_id);
    }

    gpio_put(GPIO_DUMMY_LOAD, on);
    if (duration > 0) {
        alarm_id_t new_id = add_alarm_in_ms((uint32_t)duration, on ? dummy_load_off_callback : dummy_load_on_callback, NULL, true);
        irq_state = save_and_disable_interrupts();
        if (dummy_load_alarm_id == -1) {
            dummy_load_alarm_id = new_id;
        }
        restore_interrupts(irq_state);
    }
}