#include <hardware/gpio.h>
#include <hardware/sync.h>
#include <hardware/timer.h>
#include <pico/time.h>

#include "main.h"
#include "power.h"
#include "adc.h"
#include "i2c.h"
#include "log.h"
#include "conf.h"
#include "button.h"
#include "rtc.h"
#include "ts.h"
#include "led.h"
#include "dummy_load.h"
#include "script.h"
#include "hibernate.h"
#include "warm_reboot.h"


#define GPIO_PI_HAS_3V3     11

#define MIN_VUSB_MV         4750
#define MIN_VIN_MV          5000

#define MAX_POWER_LOW_COUNTER   0
#define EARLY_POWER_CUT_LOW_TICKS_REQUIRED 2u

#define DCDC_ON_DELAY_US    10000

#define HEARTBEAT_CHECK_INTERVAL_US     60000000

#define POWER_CYCLE_INTERVAL_US     1000000

#define SYSTEM_UP_MAX_DELAY_US      30000000


int power_low_counter = 0;

uint8_t current_rpi_state = STATE_OFF;

alarm_id_t heartbeat_missed_alarm_id = -1;

uint8_t heartbeat_missing_count = 0;

gpio_event_callback_t power_cut_callback = NULL;

alarm_id_t power_off_alarm_id = -1;

alarm_id_t system_up_alarm_id = -1;

alarm_id_t rpi_off_intermittent_task_alarm_id = -1;
static alarm_id_t power_cycle_alarm_id = -1;
static volatile bool power_cycle_restart_pending = false;
static volatile bool power_cycle_restart_due = false;
static volatile bool heartbeat_check_due = false;
static volatile bool power_off_due = false;

uint8_t power_mode = POWER_MODE_NONE;

bool vin_recoverable = false;

uint8_t action_reason = 0;

static volatile bool cached_rpi_3v3_present = false;
static volatile bool hw_watchdog_reboot = false;
static volatile uint8_t failover_count = 0;
static volatile uint8_t watchdog_reset_count = 0;
static uint8_t early_power_cut_low_ticks = 0;

static uint8_t power_low_voltage_required_ticks(void) {
    uint8_t debounce = conf_get(CONF_LOW_VOLTAGE_DEBOUNCE);
    if (debounce > LOW_VOLTAGE_DEBOUNCE_MAX) {
        debounce = LOW_VOLTAGE_DEBOUNCE_MAX;
    }
    return (debounce == 0) ? 1u : debounce;
}

static void power_set_mode(uint8_t new_mode) {
    uint8_t old_mode = power_mode;
    if ((old_mode == POWER_MODE_VUSB && new_mode == POWER_MODE_VIN) ||
        (old_mode == POWER_MODE_VIN && new_mode == POWER_MODE_VUSB)) {
        if (failover_count < 255u) {
            failover_count++;
        }
    }
    power_mode = new_mode;
}

static void power_refresh_rpi_3v3_cache(void) {
    cached_rpi_3v3_present = is_rpi_3V3_on();
}

static void power_execute_power_off(void) {
    control_led(false, 0);
    debug_log("Cut Raspberry Pi's power.\n");
    power_control_pi_power(false);
}


/**
 * The first voltage reading has already crossed the threshold. Perform only
 * the additional readings configured by the user, without waiting for the
 * next polling cycle. Zero preserves the original immediate behavior.
 */
static uint8_t power_voltage_confirm_count(void) {
    uint8_t count = conf_get(CONF_VOLTAGE_CONFIRM_COUNT);
    return count <= VOLTAGE_CONFIRM_COUNT_MAX ? count : VOLTAGE_CONFIRM_COUNT_DEFAULT;
}


static bool power_confirm_vin_threshold(uint16_t threshold, bool below) {
    uint8_t count = power_voltage_confirm_count();
    for (uint8_t i = 0; i < count; ++i) {
        uint16_t vin = get_vin_mv();
        if (below ? vin >= threshold : vin < threshold) {
            return false;
        }
    }
    return true;
}


#if WP5_PRODUCT != PRODUCT_WITTY_PI_5_MINI
/**
 * In VUSB-first mode, shutdown is required only if VUSB is unavailable and
 * VIN cannot provide acceptable power. Recheck both sources on each pass.
 */
static bool power_confirm_vusb_first_low(uint16_t vlow) {
    uint8_t count = power_voltage_confirm_count();
    for (uint8_t i = 0; i < count; ++i) {
        uint16_t vusb = get_vusb_mv();
        if (vusb >= MIN_VUSB_MV) {
            return false;
        }
        uint16_t vin = get_vin_mv();
        if (vin >= MIN_VIN_MV && (vlow == 0 || vin >= vlow)) {
            return false;
        }
    }
    return true;
}


/**
 * In VIN-first mode, an available VUSB source is a fallback only when VIN
 * falls below the minimum operating voltage. Preserve that priority rule.
 */
static bool power_confirm_vin_first_low(uint16_t vlow) {
    uint8_t count = power_voltage_confirm_count();
    for (uint8_t i = 0; i < count; ++i) {
        uint16_t vin = get_vin_mv();
        if (vin >= vlow) {
            return false;
        }
        if (vin < MIN_VIN_MV && get_vusb_mv() >= MIN_VUSB_MV) {
            return false;
        }
    }
    return true;
}
#endif


static uint8_t power_get_valid_source_priority(void) {
    uint8_t priority = conf_get(CONF_PS_PRIORITY);

    if (priority == POWER_SOURCE_PRIORITY_VUSB || priority == POWER_SOURCE_PRIORITY_VIN) {
        return priority;
    }

    debug_log("Invalid power source priority: %d, fallback to Vusb first.\n", priority);
    conf_set(CONF_PS_PRIORITY, POWER_SOURCE_PRIORITY_VUSB);
    return POWER_SOURCE_PRIORITY_VUSB;
}


static bool power_is_vin_hot_standby_enabled(void) {
    uint8_t value = conf_get(CONF_VIN_HOT_STANDBY);

    if (value == 0) {
        return false;
    }
    if (value == 1) {
        return true;
    }

    debug_log("Invalid VIN_HOT_STANDBY: %d, fallback to 0.\n", value);
    conf_set(CONF_VIN_HOT_STANDBY, 0);
    return false;
}


static void power_ensure_dcdc_enabled(void) {
    if (gpio_get(GPIO_DCDC_ENABLE) == false) {
        gpio_put(GPIO_DCDC_ENABLE, true);
        busy_wait_us_32(DCDC_ON_DELAY_US);
    }
}


static void power_update_dcdc_for_vusb_mode(void) {
#if WP5_PRODUCT == PRODUCT_WITTY_PI_5_MINI
    /*
     * Witty Pi 5 Mini uses a common 5V node for USB-C and the
     * optional external DC/DC output. When VUSB is selected as
     * the actual power source, the external DC/DC must be disabled.
     * VIN_HOT_STANDBY is not applicable to Witty Pi 5 Mini.
     */
    gpio_put(GPIO_DCDC_ENABLE, false);
#else
    if (!power_is_vin_hot_standby_enabled()) {
        gpio_put(GPIO_DCDC_ENABLE, false);
        return;
    }
    // The onboard DC/DC converter on Witty Pi 5 HAT+ requires sufficient VIN.
    uint16_t vin = get_vin_mv();
    if (vin >= MIN_VIN_MV) {
        power_ensure_dcdc_enabled();
    } else {
        gpio_put(GPIO_DCDC_ENABLE, false);
    }
#endif
}


#if WP5_PRODUCT == PRODUCT_WITTY_PI_5_MINI
static bool power_control_pi_power_on_mini(uint8_t source) {

    if (source == POWER_SOURCE_PRIORITY_VUSB) {
        uint16_t vusb = get_vusb_mv();
        if (vusb < MIN_VUSB_MV) {
            power_mode = POWER_MODE_NONE;
            debug_log("Vusb is too low to power Raspberry Pi: Vusb=%dmV\n", vusb);
            return false;
        }

        power_update_dcdc_for_vusb_mode();

        gpio_put(GPIO_PI_POWER_CTRL, true);
        power_set_mode(POWER_MODE_VUSB);
        current_rpi_state = STATE_STARTING;
        reset_heatbeat_checking_timer();

        debug_log("Raspberry Pi is powered by Vusb (%dmV).\n", vusb);
        return true;
    }

    if (source == POWER_SOURCE_PRIORITY_VIN) {
        /*
         * VIN mode on Witty Pi 5 Mini means that the 5V rail is supplied
         * by an external DC/DC converter. The firmware must not assume
         * any minimum VIN because the converter may be buck, boost,
         * or buck-boost.
         */
        power_ensure_dcdc_enabled();

        uint16_t vusb = get_vusb_mv();
        uint16_t vin = get_vin_mv();

        /*
         * VUSB measures the common 5V rail on Witty Pi 5 Mini, so it can
         * be used to verify that the external DC/DC output is available.
         */
        if (vusb < MIN_VUSB_MV) {
            power_mode = POWER_MODE_NONE;
            debug_log(
                "DC/DC output is too low to power Raspberry Pi: Vusb=%dmV, Vin=%dmV\n",
                vusb,
                vin
            );
            return false;
        }

        gpio_put(GPIO_PI_POWER_CTRL, true);
        power_set_mode(POWER_MODE_VIN);
        current_rpi_state = STATE_STARTING;
        reset_heatbeat_checking_timer();

        debug_log("Raspberry Pi is powered by Vin (%dmV).\n", vin);
        return true;
    }

    power_mode = POWER_MODE_NONE;
    debug_log("Unknown power source setting: %d\n", source);
    return false;
}
#endif


// Callback when system up timeout
int64_t system_up_timeout_callback(alarm_id_t id, void *user_data) {
	control_led(false, 0);
    debug_log("Switch to ON state.\n");
    current_rpi_state = STATE_ON;
    system_up_alarm_id = -1;
    return 0;
}


// Callback when hearbeat is missed
int64_t heartbeat_missed_callback(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (heartbeat_missed_alarm_id != id) {
        return 0;
    }
    if (current_rpi_state == STATE_STOPPING || current_rpi_state == STATE_OFF) {
        heartbeat_missed_alarm_id = -1;
        return 0;
    }
    heartbeat_check_due = true;
    return HEARTBEAT_CHECK_INTERVAL_US;
}


/**
 * Reset the heartbeat checking timer when heartbeat arrives.
 */
void reset_heatbeat_checking_timer(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    heartbeat_missing_count = 0;
    heartbeat_check_due = false;
    alarm_id_t old_alarm = heartbeat_missed_alarm_id;
    heartbeat_missed_alarm_id = -1;
    restore_interrupts(irq_state);

    if (old_alarm >= 0) {
        cancel_alarm(old_alarm);
    }
    heartbeat_missed_alarm_id = add_alarm_in_us(HEARTBEAT_CHECK_INTERVAL_US, heartbeat_missed_callback, NULL, true);
}


/**
 * Clear system up timer when heartbeat arrives.
 */
void clear_system_up_timer(void) {
	if (system_up_alarm_id != -1) {
		cancel_alarm(system_up_alarm_id);
		system_up_timeout_callback(system_up_alarm_id, NULL);
		system_up_alarm_id = -1;
	}
}


// Callback for running intermittent task, when Raspberry Pi is off
int64_t rpi_off_intermittent_task_callback(alarm_id_t id, void *user_data) {
	rpi_off_intermittent_task();
	uint8_t pulse_interval = conf_get(CONF_PULSE_INTERVAL);
	if (pulse_interval == 0) {
		pulse_interval = 1;
	}
	return (int64_t)pulse_interval * 1000000;
}


// Schedule the task when Raspberry Pi is off
void schedule_rpi_off_intermittent_task(void) {
	uint8_t pulse_interval = conf_get(CONF_PULSE_INTERVAL);
	if (pulse_interval == 0) {
		pulse_interval = 1;
	}
	cancel_alarm(rpi_off_intermittent_task_alarm_id);
	rpi_off_intermittent_task_alarm_id = add_alarm_in_us((int64_t)pulse_interval * 1000000, rpi_off_intermittent_task_callback, NULL, true);
}


/**
 * Initialize power manager
 */
void power_init(void) {
	power_low_counter = 0;
	heartbeat_missing_count = 0;
	power_cut_callback = NULL;
	heartbeat_missed_alarm_id = -1;
	power_off_alarm_id = -1;
	system_up_alarm_id = -1;
	rpi_off_intermittent_task_alarm_id = -1;
	power_cycle_alarm_id = -1;
	power_cycle_restart_pending = false;
	power_cycle_restart_due = false;
	heartbeat_check_due = false;
	power_off_due = false;
	early_power_cut_low_ticks = 0;

	gpio_init(GPIO_PI_HAS_3V3);
	gpio_set_dir(GPIO_PI_HAS_3V3, GPIO_IN);
	gpio_set_input_enabled(GPIO_PI_HAS_3V3, false); // Disable by default due to RP2350-E9
	power_refresh_rpi_3v3_cache();

	if (warm_reboot_was_handoff()) {
		if (!warm_reboot_gp12_preserved()) {
			gpio_init(GPIO_DCDC_ENABLE);
			gpio_set_dir(GPIO_DCDC_ENABLE, GPIO_OUT);
			gpio_put(GPIO_DCDC_ENABLE, false);
		}
		if (!warm_reboot_gp13_preserved()) {
			gpio_init(GPIO_PI_POWER_CTRL);
			gpio_set_dir(GPIO_PI_POWER_CTRL, GPIO_OUT);
			gpio_put(GPIO_PI_POWER_CTRL, false);
		}
		if (warm_reboot_has_action_reason()) {
			action_reason = warm_reboot_saved_action_reason();
		}
		if (warm_reboot_rpi_was_on()) {
			current_rpi_state = STATE_ON;
			power_mode = warm_reboot_saved_power_mode();
			reset_heatbeat_checking_timer();
		} else {
			current_rpi_state = STATE_OFF;
			power_mode = POWER_MODE_NONE;
			schedule_rpi_off_intermittent_task();
		}
		return;
	}

	current_rpi_state = STATE_OFF;
	power_mode = POWER_MODE_NONE;

    gpio_init(GPIO_DCDC_ENABLE);
    gpio_set_dir(GPIO_DCDC_ENABLE, GPIO_OUT);
    gpio_put(GPIO_DCDC_ENABLE, false);

    gpio_init(GPIO_PI_POWER_CTRL);
    gpio_set_dir(GPIO_PI_POWER_CTRL, GPIO_OUT);
    gpio_put(GPIO_PI_POWER_CTRL, false);
    
    // Turn on DC/DC converter, if VIN has priority
    gpio_put(GPIO_DCDC_ENABLE, power_get_valid_source_priority() == POWER_SOURCE_PRIORITY_VIN);
	
	schedule_rpi_off_intermittent_task();
}



/**
 * Controll Raspberry Pi's power
 * 
 * @param on true to power Raspberry Pi, false to cut power
 * @return true if action performed successfully, false otherwise
 */
bool power_control_pi_power(bool on) {
    if (on) {   // Try to power Raspberry Pi
        if (gpio_get(GPIO_PI_POWER_CTRL) == true) {
            debug_log("Can not turn on: Pi power is already on.\n");
            return false;
        }
        uint8_t priority = power_get_valid_source_priority();

#if WP5_PRODUCT == PRODUCT_WITTY_PI_5_MINI
        // Witty Pi 5 Mini source selection logic
        return power_control_pi_power_on_mini(priority);
#else
        // Witty Pi 5 HAT+ source selection logic
        if (priority == POWER_SOURCE_PRIORITY_VUSB) {   // VUSB has priority
            uint16_t vusb = get_vusb_mv();
            if (vusb >= MIN_VUSB_MV) {  // Vusb is high enough
                power_update_dcdc_for_vusb_mode();
                gpio_put(GPIO_PI_POWER_CTRL, true);
                power_set_mode(POWER_MODE_VUSB);
                current_rpi_state = STATE_STARTING;
                reset_heatbeat_checking_timer();
                power_refresh_rpi_3v3_cache();
                debug_log("Raspberry Pi is powered by Vusb (%dmV).\n", vusb);
                return true;
            } else {  // Vusb is too low
                uint16_t vin = get_vin_mv();
                if (vin >= MIN_VIN_MV) {    // Vin is high enough
                    power_ensure_dcdc_enabled();
                    gpio_put(GPIO_PI_POWER_CTRL, true);
                    current_rpi_state = STATE_STARTING;
                    debug_log("Raspberry Pi is powered by Vin (%dmV).\n", vin);
					power_set_mode(POWER_MODE_VIN);
                    reset_heatbeat_checking_timer();
                    power_refresh_rpi_3v3_cache();
                    return true;
    
                } else {    // Vin is also too low
					power_mode = POWER_MODE_NONE;
                    debug_log("Voltage is too low to power Raspberry Pi: Vusb=%dmV, Vin=%dmV\n", vusb, vin);
                    return false;
                }
            }
        } else if (priority == POWER_SOURCE_PRIORITY_VIN) { // VIN has priority
            // Make sure DC/DC is on  
			power_ensure_dcdc_enabled();
			uint16_t vin = get_vin_mv();
			if (vin >= MIN_VIN_MV) {    // Vin is high enough
				gpio_put(GPIO_PI_POWER_CTRL, true);
				power_set_mode(POWER_MODE_VIN);
				current_rpi_state = STATE_STARTING;
				reset_heatbeat_checking_timer();
				power_refresh_rpi_3v3_cache();
				debug_log("Raspberry Pi is powered by Vin (%dmV).\n", vin);
				return true;
			} else {	// Vin is too low
				uint16_t vusb = get_vusb_mv();
				if (vusb >= MIN_VUSB_MV) {  // Vusb is high enough
					gpio_put(GPIO_PI_POWER_CTRL, true);
					power_set_mode(POWER_MODE_VUSB);
					current_rpi_state = STATE_STARTING;
					reset_heatbeat_checking_timer();
					power_refresh_rpi_3v3_cache();
					debug_log("Raspberry Pi is powered by Vusb (%dmV).\n", vusb);
					return true;
				} else {	// Vusb is also too low
					power_mode = POWER_MODE_NONE;
                    debug_log("Voltage is too low to power Raspberry Pi: Vin=%dmV, Vusb=%dmV\n", vin, vusb);
                    return false;
				}
			}
        } else {
			power_mode = POWER_MODE_NONE;
            debug_log("Unkown power source priority: %d\n", priority);
            return false;
        }
#endif
    } else {    // Try to cut Raspberry Pi's power
        if (gpio_get(GPIO_PI_POWER_CTRL) == false) {
            debug_log("Can not cut power: Pi is not powered.\n");
            return false;
        }
		request_rpi_shutdown(false);
        gpio_put(GPIO_PI_POWER_CTRL, false);
		gpio_put(GPIO_DCDC_ENABLE, power_get_valid_source_priority() == POWER_SOURCE_PRIORITY_VIN);
		power_mode = POWER_MODE_NONE;
        current_rpi_state = STATE_OFF;
        early_power_cut_low_ticks = 0;
        power_refresh_rpi_3v3_cache();
        debug_log("Switch to OFF state.\n");
        schedule_rpi_off_intermittent_task();
        if (power_cut_callback) {
            power_cut_callback();
        }
        return true;
    }
}


/**
 * Check whether Raspberry Pi is powered
 * 
 * @return true if Raspberry Pi is powered, false otherwise
 */
bool is_rpi_powered(void) {
    if (gpio_get(GPIO_PI_POWER_CTRL) == true) {
        return true;
    }
    return false;
}


/**
 * Request Raspberry Pi to startup
 * 
 * @param reason The reason for startup (defined by ACTION_REASON_??? macro)
 * @return true if request successfully, false otherwise
 */
bool request_startup(uint8_t reason) {
    if (current_rpi_state == STATE_OFF) {

        uint32_t irq_state = save_and_disable_interrupts();
        alarm_id_t pending_restart_alarm = power_cycle_alarm_id;
        power_cycle_alarm_id = -1;
        power_cycle_restart_pending = false;
        power_cycle_restart_due = false;
        restore_interrupts(irq_state);
        if (pending_restart_alarm >= 0) {
            cancel_alarm(pending_restart_alarm);
        }

        hibernate_clear_forced_entry();

        action_reason = (reason << 4) | (action_reason & 0xF);  // Set action reason
        
		apply_dst_if_needed();	// Apply DST if needed
		
		cancel_alarm(rpi_off_intermittent_task_alarm_id);
		control_led(true, 0);

        debug_log("Switch to STARTING state.\n");
        bool powered = power_control_pi_power(true);
        if (!powered) {
            debug_log("Powering Raspberry Pi failed.\n");
            control_led(false, 0);
            schedule_rpi_off_intermittent_task();
            return false;
        }

        system_up_alarm_id = add_alarm_in_us(SYSTEM_UP_MAX_DELAY_US, system_up_timeout_callback, NULL, true);

        if (reason == ACTION_REASON_VIN_RECOVER) {
            power_clear_vin_recoverable();
        }

        if (!load_script(true)) {   // Schedule next shutdown
			load_and_schedule_alarm(false);
		}
    } else if (current_rpi_state == STATE_ON) {
        debug_log("Current state is already ON state.\n");
        gpio_put(GPIO_PI_POWER_CTRL, true);
    } else {
        debug_log("Can not request startup at this state: %d\n", current_rpi_state);
        return false;
    }
    return true;
}


static int64_t power_cycle_restart_callback(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (power_cycle_restart_pending && power_cycle_alarm_id == id) {
        power_cycle_alarm_id = -1;
        power_cycle_restart_due = true;
    }
    return 0;
}


void restart_after_power_cut(void) {
    power_cut_callback = NULL;
    cancel_alarm(rpi_off_intermittent_task_alarm_id);
    rpi_off_intermittent_task_alarm_id = -1;
    cancel_alarm(power_cycle_alarm_id);
    power_cycle_restart_due = false;
    power_cycle_restart_pending = true;
    power_cycle_alarm_id = add_alarm_in_us(
        POWER_CYCLE_INTERVAL_US,
        power_cycle_restart_callback,
        NULL,
        true
    );
    if (power_cycle_alarm_id < 0) {
        debug_log("Failed to schedule power-cycle timer; restarting immediately.\n");
        power_cycle_restart_due = true;
    }
}


int64_t power_off_callback(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (power_off_alarm_id == id) {
        power_off_alarm_id = -1;
        power_off_due = true;
    }
    return 0;
}


/**
 * Request Raspberry Pi to shutdown
 *
 * @param restart Whether restart is needed
 * @param reason The reason for shutdown (defined by ACTION_REASON_??? macro)
 * @return true if request successfully, false otherwise
 */
bool request_shutdown(bool restart, uint8_t reason) {
    if (current_rpi_state == STATE_ON) {

        if (!restart) {
            hibernate_request_forced_entry();
        }

        if (reason == ACTION_REASON_MISSED_HEARTBEAT && watchdog_reset_count < 255u) {
            watchdog_reset_count++;
        }

        action_reason = (action_reason & 0xF0) | (reason & 0xF);  // Set action reason
        
		request_rpi_shutdown(true);
		control_led(true, 0);
        debug_log("Switch to STOPPING state.\n");
        current_rpi_state = STATE_STOPPING;
        early_power_cut_low_ticks = 0;
        power_cut_callback = restart ? restart_after_power_cut : NULL;
		uint64_t delay = (uint64_t)conf_get(CONF_POWER_CUT_DELAY) * 1000000;
		power_off_due = false;
        power_off_alarm_id = add_alarm_in_us(delay, power_off_callback, NULL, true);
        
        if (!restart) { // Schedule next startup
            if (!load_script(true)) {
    		    load_and_schedule_alarm(true);
    	    }
	    }
    } else if (current_rpi_state == STATE_OFF) {
        debug_log("Current state is already OFF state.\n");
        gpio_put(GPIO_PI_POWER_CTRL, false);
    } else if (current_rpi_state != STATE_STOPPING) {   // Software may inform the shutdown/reboot when state is STATE_STOPPING
        debug_log("Can not request shutdown at this state: %d\n", current_rpi_state);
        return false;
    }
    return true;
}


/**
 * Get the current power mode
 *
 * @return POWER_MODE_VUSB or POWER_MODE_VIN
 */
uint8_t get_power_mode(void) {
    return power_mode;
}


/**
 * Intermittent task when Raspberry Pi is off.
 * Will blink LED and drive dummy load according to configuration.
 *
 * @return The configured time (in ms) for the task
 */
uint8_t rpi_off_intermittent_task(void) {
	uint8_t blink_led = conf_get(CONF_BLINK_LED);
	if (blink_led != 0) {
		control_led(true, blink_led);
	}
	uint8_t dummy_load = conf_get(CONF_DUMMY_LOAD);
	if (dummy_load != 0) {
		dummy_load_control(true, dummy_load);
	}
	return blink_led > dummy_load ? blink_led : dummy_load;
}


#if WP5_PRODUCT == PRODUCT_WITTY_PI_5_MINI
static int power_source_polling_mini(uint8_t source) {

    if (source == POWER_SOURCE_PRIORITY_VUSB) {
        /*
         * On Witty Pi 5 Mini, the configured source is authoritative.
         * Do not try to infer the source from VIN/VUSB voltage levels.
         */
        power_update_dcdc_for_vusb_mode();
        power_set_mode(POWER_MODE_VUSB);
        power_low_counter = 0;
        return POWERED_BY_VUSB_NO_ACTION;
    }

    if (source == POWER_SOURCE_PRIORITY_VIN) {

        power_ensure_dcdc_enabled();

        power_set_mode(POWER_MODE_VIN);

        uint16_t vin = get_vin_mv();
        uint16_t vlow = conf_get(CONF_LOW_VOLTAGE) * 100;

        if (vlow == 0 || vin >= vlow) {
            power_low_counter = 0;
            return POWERED_BY_VIN_NO_ACTION;
        }

        if (current_rpi_state != STATE_ON) {
            power_low_counter = 0;
            return POWERED_BY_VIN_NO_ACTION;
        }

        power_low_counter++;

        if (power_low_counter >= power_low_voltage_required_ticks()) {
            if (!power_confirm_vin_threshold(vlow, true)) {
                power_low_counter = 0;
                return POWER_LOW_PENDING;
            }
            vin_recoverable = true;
            debug_log("Power low: Vin=%dmV, Vlow=%dmV\n", vin, vlow);
            request_shutdown(false, ACTION_REASON_VIN_DROP);
            return POWER_LOW_SHUTDOWN;
        }

        return POWER_LOW_PENDING;
    }

    return PI_NOT_POWERED;
}
#endif

/**
 * Poll power sources and decide the current power mode.
 * Will also request startup/shutdown according to configuration.
 *
 * @return The integer as polling result
 */
int power_source_polling(void) {
    
	uint8_t priority = power_get_valid_source_priority();
	bool rpi_3v3 = is_rpi_3V3_on();
	cached_rpi_3v3_present = rpi_3v3;
	
	if (gpio_get(GPIO_PI_POWER_CTRL) == true) {     // Raspberry Pi is powered

        if (current_rpi_state == STATE_STOPPING && conf_get(CONF_EARLY_POWER_CUT) == 1) {
            if (!rpi_3v3) {
                early_power_cut_low_ticks++;
                if (early_power_cut_low_ticks >= EARLY_POWER_CUT_LOW_TICKS_REQUIRED) {
                    early_power_cut_low_ticks = 0;
                    uint32_t irq_state = save_and_disable_interrupts();
                    alarm_id_t pending_off = power_off_alarm_id;
                    power_off_alarm_id = -1;
                    power_off_due = false;
                    restore_interrupts(irq_state);
                    if (pending_off >= 0) {
                        cancel_alarm(pending_off);
                    }
                    debug_log("Early power cut: RPi 3.3V stayed low for %u ticks.\n",
                              EARLY_POWER_CUT_LOW_TICKS_REQUIRED);
                    power_execute_power_off();
                    return PI_NOT_POWERED;
                }
            } else {
                early_power_cut_low_ticks = 0;
            }
        } else {
            early_power_cut_low_ticks = 0;
        }

#if WP5_PRODUCT == PRODUCT_WITTY_PI_5_MINI
        return power_source_polling_mini(priority);
#else
		if (priority == POWER_SOURCE_PRIORITY_VUSB) {   // VUSB has prioity
			
			uint16_t vusb = get_vusb_mv();
			
            if (vusb >= MIN_VUSB_MV) {  // Vusb is high enough
                power_update_dcdc_for_vusb_mode();
                power_set_mode(POWER_MODE_VUSB);
                power_low_counter = 0;
                return POWERED_BY_VUSB_NO_ACTION;
                
            } else {  // Vusb is too low
                uint16_t vin = get_vin_mv();
                uint16_t vlow = conf_get(CONF_LOW_VOLTAGE) * 100;
                if (vin >= MIN_VIN_MV) {    // Vin is high enough
                    power_ensure_dcdc_enabled();
					power_set_mode(POWER_MODE_VIN);
					if (vlow == 0 || vin >= vlow) {
                        power_low_counter = 0;
                        return POWERED_BY_VIN_NO_ACTION;
                    }
                } 
                // Vin is lower than MIN_VIN_MV, or lower than Vlow
                if (current_rpi_state != STATE_ON) {
                    power_low_counter = 0;
                    return POWERED_BY_VIN_NO_ACTION;
                }
                power_low_counter ++;
                if (power_low_counter >= power_low_voltage_required_ticks()) {
                    if (!power_confirm_vusb_first_low(vlow)) {
                        power_low_counter = 0;
                        return POWER_LOW_PENDING;
                    }
                    vin_recoverable = true;
                    debug_log("Power low: Vusb=%dmV, Vin=%dmV, Vlow=%dmV\n", vusb, vin, vlow);
                    request_shutdown(false, ACTION_REASON_VIN_DROP);
                    return POWER_LOW_SHUTDOWN;
                }
                return POWER_LOW_PENDING;
            }
		} else if (priority == POWER_SOURCE_PRIORITY_VIN) { // VIN has priority

		    power_ensure_dcdc_enabled();

			uint16_t vin = get_vin_mv();
			uint16_t vusb = get_vusb_mv();
			
			if (vin >= MIN_VIN_MV || vusb < MIN_VUSB_MV) {    // Vin is high enough, or Vusb is too low
				power_set_mode(POWER_MODE_VIN);
				uint16_t vlow = conf_get(CONF_LOW_VOLTAGE) * 100;
				if (vlow == 0 || vin >= vlow) {
				    power_low_counter = 0;
				    return POWERED_BY_VIN_NO_ACTION;
				} else {
				    if (current_rpi_state != STATE_ON) {
				        power_low_counter = 0;
				        return POWERED_BY_VIN_NO_ACTION;
				    }
				    power_low_counter ++;
				    if (power_low_counter >= power_low_voltage_required_ticks()) {
                        if (!power_confirm_vin_first_low(vlow)) {
                            power_low_counter = 0;
                            return POWER_LOW_PENDING;
                        }
				        vin_recoverable = true;
    					debug_log("Power low: Vin=%dmV, Vlow=%dmV\n", vin, vlow);
    					request_shutdown(false, ACTION_REASON_VIN_DROP);
    					return POWER_LOW_SHUTDOWN;
				    }
				    return POWER_LOW_PENDING;
				}
			} else {	// Vin is not high enough and Vusb is high enough
			    power_set_mode(POWER_MODE_VUSB);
			    power_low_counter = 0;
			    return POWERED_BY_VUSB_NO_ACTION;
			}
		}
#endif
	} else {    // Raspberry Pi is not powered
		power_mode = POWER_MODE_NONE;
		early_power_cut_low_ticks = 0;
		
		if (!power_is_restart_pending() &&
		    can_vin_turn_on_rpi() &&
		    !can_cur_time_turn_off_rpi() &&
		    !can_temperature_turn_off_rpi()) {
		    debug_log("Startup occurs due to high Vin.\n");
			request_startup(ACTION_REASON_VIN_RECOVER);
			return POWER_RECOVER_STARTUP;
		}
		
		return PI_NOT_POWERED;
	}
    
    return PI_NOT_POWERED;
}


/**
 * Check whether Raspberry Pi can be woke up by VIN (higher than recovery voltage)
 *
 * @return true or false
 */
bool can_vin_turn_on_rpi(void) {
    if (vin_recoverable) {
    	uint16_t vrec = conf_get(CONF_RECOVERY_VOLTAGE) * 100;
    	if (vrec != 0) {
    		uint16_t vin = get_vin_mv();
            if (vin >= vrec && power_confirm_vin_threshold(vrec, false)) {
    			debug_log("Vin=%dmV, Vrec=%dmV\n", vin, vrec);
    			return true;
    		}
    	}
    }
	return false;
}


/**
 * Check whether Raspberry Pi can be shut down by VIN (lower than low voltage)
 * The checking is skipped if power mode is not POWER_MODE_VIN
 *
 * @return true or false
 */
bool can_vin_turn_off_rpi(void) {
	if (power_mode == POWER_MODE_VIN) {
		uint16_t vlow = conf_get(CONF_LOW_VOLTAGE) * 100;
		if (vlow != 0) {
			uint16_t vin = get_vin_mv();
			if (vin < vlow && power_confirm_vin_threshold(vlow, true)) {
				debug_log("Vin=%dmV, Vlow=%dmV\n", vin, vlow);
				return true;
			}
		}
	}
	return false;
}


/**
 * Check whether Raspberry Pi's 3.3V is currently ON
 *
 * @return true or false
 */
bool is_rpi_3V3_on(void) {
    // Temporarily enable the input to read voltage level on RPi's 3V3
    gpio_set_input_enabled(GPIO_PI_HAS_3V3, true);
    bool state = gpio_get(GPIO_PI_HAS_3V3);
    // Disable the input after usage, due to RP2350-E9
    gpio_set_input_enabled(GPIO_PI_HAS_3V3, false);
    return state;
}


/**
 * Get the latest action reason
 *
 * @return The latest action reason. Higher 4 bits for startup and lower 4 bits for shutdown.
 */
uint8_t get_action_reason(void) {
    return action_reason;
}


/**
 * Check the vin_recoverable flag (if device can be recovered by VIN)
 *
 * @return true or false
 */
bool power_is_vin_recoverable(void) {
    return vin_recoverable;
}


/**
 * Clear the vin_recoverable flag
 */
void power_clear_vin_recoverable(void) {
    vin_recoverable = false;
}


/**
 * Restore vin_recoverable flag after hibernation
 *
 * @param recoverable vin_recoverable value to be restored
 */
void power_restore_vin_recoverable_after_hibernate(bool recoverable) {
    vin_recoverable = recoverable;
}

bool power_is_restart_pending(void) {
    return power_cycle_restart_pending;
}

void power_process_task(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    bool hb_due = heartbeat_check_due;
    heartbeat_check_due = false;
    bool off_due = power_off_due;
    power_off_due = false;
    bool restart_due = power_cycle_restart_due;
    if (restart_due) {
        power_cycle_restart_due = false;
        power_cycle_restart_pending = false;
        power_cycle_alarm_id = -1;
    }
    restore_interrupts(irq_state);

    if (hb_due && (current_rpi_state == STATE_STARTING || current_rpi_state == STATE_ON)) {
        uint8_t allowed = conf_get(CONF_WATCHDOG);
        if (allowed != 0) {
            heartbeat_missing_count++;
            debug_log("Heartbeat is missed (%d/%d).\n", heartbeat_missing_count, allowed);
            if (heartbeat_missing_count > allowed) {
                debug_log("Missing too many heartbeats: power cycle is required.\n");
                request_shutdown(true, ACTION_REASON_MISSED_HEARTBEAT);
                heartbeat_missing_count = 0;
            }
        }
    }

    if (off_due) {
        power_execute_power_off();

        /* Handle immediate alarm-pool-full fallback triggered by restart_after_power_cut(). */
        irq_state = save_and_disable_interrupts();
        if (power_cycle_restart_due) {
            restart_due = true;
            power_cycle_restart_due = false;
            power_cycle_restart_pending = false;
            power_cycle_alarm_id = -1;
        }
        restore_interrupts(irq_state);
    }

    if (restart_due) {
        debug_log("Restart as previously requested.\n");
        if (current_rpi_state == STATE_OFF) {
            request_startup(ACTION_REASON_REBOOT);
        }
    }
}

bool power_get_cached_rpi_3v3_present(void) {
    return cached_rpi_3v3_present;
}

void power_set_hw_watchdog_reboot(bool rebooted) {
    hw_watchdog_reboot = rebooted;
}

bool power_was_hw_watchdog_reboot(void) {
    return hw_watchdog_reboot;
}

uint8_t power_get_failover_count(void) {
    return failover_count;
}

uint8_t power_get_watchdog_reset_count(void) {
    return watchdog_reset_count;
}

void power_restore_telemetry_after_hibernate(uint8_t failovers, uint8_t wd_resets) {
    failover_count = failovers;
    watchdog_reset_count = wd_resets;
}

void power_restore_warm_handoff_early(void) {
    if (!warm_reboot_was_handoff()) {
        return;
    }
    if (warm_reboot_rpi_was_on()) {
        current_rpi_state = STATE_ON;
        power_mode = warm_reboot_saved_power_mode();
    }
    if (warm_reboot_has_action_reason()) {
        action_reason = warm_reboot_saved_action_reason();
    }
}