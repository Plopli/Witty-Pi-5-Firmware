#include <hardware/gpio.h>
#include <hardware/sync.h>
#include <pico/time.h>

#include "led.h"

static alarm_id_t led_alarm_id = -1;


/**
 * Initialize the LED controller
 */                                                      
void led_init(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    alarm_id_t old_id = led_alarm_id;
    led_alarm_id = -1;
    restore_interrupts(irq_state);

    if (old_id >= 0) {
        cancel_alarm(old_id);
    }
	gpio_init(GPIO_LED);
    gpio_set_dir(GPIO_LED, GPIO_OUT);
}


// Callback for turnning on the LED
int64_t led_on_callback(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (led_alarm_id == id) {
        led_alarm_id = -1;
    }
    gpio_put(GPIO_LED, true);
    return 0;
}


// Callback for turnning off the LED
int64_t led_off_callback(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (led_alarm_id == id) {
        led_alarm_id = -1;
    }
    gpio_put(GPIO_LED, false);
    return 0;
}


/**
 * Control the on-board white LED
 * 
 * @param on Whether to turn on the LED
 * @param duration Duration (in ms) before toggling the LED state, 0 means no toggle
 */
void control_led(bool on, int duration) {
    uint32_t irq_state = save_and_disable_interrupts();
    alarm_id_t old_id = led_alarm_id;
    led_alarm_id = -1;
    restore_interrupts(irq_state);

    if (old_id >= 0) {
        cancel_alarm(old_id);
    }

    gpio_put(GPIO_LED, on);
    if (duration > 0) {
        alarm_id_t new_id = add_alarm_in_ms((uint32_t)duration, on ? led_off_callback : led_on_callback, NULL, true);
        irq_state = save_and_disable_interrupts();
        if (led_alarm_id == -1) {
            led_alarm_id = new_id;
        }
        restore_interrupts(irq_state);
    }
}