#include <stdio.h>
#include <pico/stdlib.h>
#include <hardware/gpio.h>
#include <hardware/powman.h>
#include <hardware/clocks.h>
#include <hardware/watchdog.h>
#include <bsp/board.h>
#include <tusb.h>

#include "flash.h"
#include "log.h"
#include "rtc.h"
#include "ts.h"
#include "i2c.h"
#include "fatfs_disk.h"
#include "adc.h"
#include "conf.h"
#include "button.h"
#include "power.h"
#include "main.h"
#include "script.h"
#include "gpio.h"
#include "dummy_load.h"
#include "led.h"
#include "id_eeprom.h"
#include "util.h"
#include "bootsel_button.h"
#include "hibernate.h"
#include "usb_msc_device.h"
#include "dst.h"
#include "action_scheduler.h"
#include "file_admin.h"
#include "warm_reboot.h"
#include "ota.h"


#define FACTORY_RESET_TIMEOUT_US	5000000

static char event_str[128];

bool output = false;

int delay = 500;

bool factory_reset_pending = false;

alarm_id_t factory_reset_cancel_alarm_id = -1;
alarm_id_t factory_reset_blink_alarm_id = -1;


/**
 * Print the current state of Raspberry Pi in log
 */
void log_current_rpi_state(void) {
    switch (current_rpi_state) {
        case STATE_OFF:
            debug_log("Raspberry Pi is not powered.\n");
            break;
        case STATE_STARTING:
            debug_log("Raspberry Pi is starting up.\n");
            break;
        case STATE_ON:
            debug_log("Raspberry Pi is running.\n");
            break;
        case STATE_STOPPING:
            debug_log("Raspberry Pi is shutting down.\n");
            break;
        default:
            debug_log("Raspberry Pi is in unknown state: %d\n", current_rpi_state);
            break;
    }
}


// Callback for cancelling factory reset
int64_t factory_reset_cancel_callback(alarm_id_t id, void *user_data) {
    debug_log("Factory reset cancelled.\n");
	factory_reset_pending = false;
	cancel_alarm(factory_reset_blink_alarm_id);
    return 0;
}


// Callback for factory reset blinking
int64_t factory_reset_blink_callback(alarm_id_t id, void *user_data) {
	control_led(true, 200);
    return 600000;
}


// Callback for long pressing BOOTSEL button
void bootsel_long_pressed_callback() {
	debug_log("Factory reset is pending, wait for button click...\n");
	factory_reset_pending = true;
	cancel_alarm(factory_reset_cancel_alarm_id);
	factory_reset_cancel_alarm_id = add_alarm_in_us(FACTORY_RESET_TIMEOUT_US, factory_reset_cancel_callback, NULL, true);
	cancel_alarm(factory_reset_blink_alarm_id);
	factory_reset_blink_alarm_id = add_alarm_in_us(0, factory_reset_blink_callback, NULL, true);
}


// Callback for pressing button
void button_pressed_callback() {

}


// Callback for releasing button
void button_released_callback() {
	if (factory_reset_pending) {	// Factory reset is pending, perform it

		cancel_alarm(factory_reset_cancel_alarm_id);
		cancel_alarm(factory_reset_blink_alarm_id);
		tud_msc_start_stop_cb(0, 0, false, true);
		debug_log("Factory reset in progress...\n");
		control_led(true, 0);

		// Format the disk
		unmount_fatfs();
		flash_fatfs_init();
		mount_fatfs();
		create_default_dirs();

		// Re-initialize configration
		conf_init();

		control_led(false, 0);
		debug_log("Factory reset done.\n");
		factory_reset_pending = false;

	} else if (!is_rpi_powered()) {	// Raspberry Pi is not powered, request startup

        request_startup(ACTION_REASON_BUTTON_CLICK);

    } else {	// Raspberry Pi is powered, request shutdown

        request_shutdown(false, ACTION_REASON_BUTTON_CLICK);

    }
}


// Callback for long pressing button
void button_long_pressed_callback() {

}


/**
 * Recover an RTC startup alarm that becomes due during a timer pulse wake.
 *
 * The first RTC check at boot may see no alarm, but RTC_INT can assert while
 * hibernate_enter() flushes flash or prepares POWMAN. Handle the original
 * startup action before load_script(true) can advance it to the next cycle.
 * Only an asserted RTC interrupt or RX8025 alarm flag qualifies as an event.
 */
static bool recover_rtc_alarm_during_pulse_wake(const char *phase, uint32_t wake_flags) {
    uint32_t active_gpio = hibernate_get_active_gpio_flags();
    bool rtc_int_active = (active_gpio & HIBERNATE_ACTIVE_RTC) != 0;
    bool rtc_alarm_pending = rtc_is_alarm_pending();

    if (!rtc_int_active && !rtc_alarm_pending) {
        return false;
    }

    uint8_t alarm_type = rtc_get_alarm_type();
    if (alarm_type != ALARM_TYPE_STARTUP || !dst_configured_alarm_ready(false)) {
        debug_log("RTC/pulse wake collision (%s): wake=0x%08lx GPIO=0x%02lx AF=%u type=%u; startup not due.\n",
                  phase, (unsigned long)wake_flags, (unsigned long)active_gpio,
                  rtc_alarm_pending ? 1u : 0u, (unsigned int)alarm_type);
        return false;
    }

    debug_log("RTC/pulse wake race recovered (%s): wake=0x%08lx GPIO=0x%02lx AF=%u; dispatch startup before script reload.\n",
              phase, (unsigned long)wake_flags, (unsigned long)active_gpio,
              rtc_alarm_pending ? 1u : 0u);
    rtc_alarm_occuried_callback();
    schedule_mark_processed_this_boot();
    rtc_clear_alarm_flag();
    (void)rtc_take_gpio_alarm();  // Discard the IRQ edge for this handled alarm.
    return true;
}


// Firmware main function
int main() {
    warm_reboot_early_init();
    if (warm_reboot_was_handoff()) {
        power_restore_warm_handoff_early();
    }

	stdio_init_all();

    if(!mount_fatfs()) {  // Mount file system
        bootsel_long_pressed_callback();    // No file system, prepare for factory reset
    }

    create_default_dirs();  // Create default directories

    conf_init();    // Initialize configration

	// Set System clock
	uint32_t freq_mhz = (uint32_t)conf_get(CONF_SYS_CLOCK_MHZ);
	if (freq_mhz == 48 || !set_sys_clock_khz(freq_mhz * 1000, false)) {
		set_sys_clock_48mhz();
	}

	gpio_manager_init();// Initialize GPIO manager

	id_eeprom_init();   // Initialize ID EEPROM manager

    adc_channels_init();// Initialize ADC channels

    i2c_devices_init(); // Initialize I2C devices

    hibernate_init();   // Initialize hibernation manager

    if (warm_reboot_was_handoff() && warm_reboot_has_telemetry()) {
        power_restore_telemetry_after_hibernate(
            warm_reboot_saved_failover_count(),
            warm_reboot_saved_watchdog_resets()
        );
    }
    warm_reboot_tbyb_init();
    ota_init();

    bool resumed_from_hibernate = hibernate_was_resumed();
    int hibernate_ts_alert_status = -1;
    if (resumed_from_hibernate &&
        ((hibernate_get_wakeup_flags() & WAKEUP_SOURCE_TS) ||
         !gpio_get(GPIO_TS_INT))) {
        // TMP112 register reads during ts_init() clear pending alerts.
        hibernate_ts_alert_status = ts_capture_alert_status();
    }

    action_scheduler_init();

    rtc_init(rtc_alarm_occuried_callback); // Initialize RTC
    dst_register_config_callbacks();

    bool wd_reboot = !warm_reboot_was_handoff() && watchdog_caused_reboot();
    power_set_hw_watchdog_reboot(wd_reboot);
    if (wd_reboot) {
        debug_log("WARNING: MCU rebooted by hardware watchdog!\n");
    }

    ts_init(ts_below_temperature_callback, ts_over_temperature_callback); // Initialize temperature sensor

    button_init(button_pressed_callback, button_released_callback, button_long_pressed_callback);  // Initialize button

    power_init();   // Initialize power manager

    if (warm_reboot_was_handoff()) {
        debug_log("Warm reboot handoff OK (GP13=%d GP12=%d mode=%d slot=%d tbyb=%d)\n",
                  warm_reboot_gp13_preserved() ? 1 : 0,
                  warm_reboot_gp12_preserved() ? 1 : 0,
                  (int)warm_reboot_saved_power_mode(),
                  (int)warm_reboot_get_active_partition(),
                  warm_reboot_tbyb_is_pending() ? 1 : 0);
    }

    dummy_load_init();  // Initialize dummy load controller

	led_init();	// Initialize LED controller

    /* A timer marked for DST must be distinguished from an ordinary pulse.
     * Other wake sources also perform a recovery check for a missed transition.
     * Regular pulse wakeups do not recalculate DST rules. */
    uint32_t initial_wake_flags = resumed_from_hibernate
        ? hibernate_get_wakeup_flags() : WAKEUP_SOURCE_RESET;
    bool dst_timer_wakeup = hibernate_was_dst_timer_wakeup();
    if (dst_timer_wakeup) {
        debug_log("DST: POWMAN timer wake (flags=0x%08lx).\n",
                  (unsigned long)initial_wake_flags);
    }
    bool dst_changed = false;
    if (!resumed_from_hibernate || dst_timer_wakeup ||
        (initial_wake_flags & (WAKEUP_SOURCE_BUTTON | WAKEUP_SOURCE_RTC |
                               WAKEUP_SOURCE_TS))) {
        dst_changed = dst_process_due_transition();
    }
    bool dst_action_dispatched = false;
    bool pulse_hibernate_failed = false;

	if (resumed_from_hibernate) {

    	uint32_t wake_flags = hibernate_get_wakeup_flags();
    	bool rtc_alarm_pending = rtc_is_alarm_pending();
        bool rtc_alarm_armed = rtc_get_alarm_type() != ALARM_TYPE_NONE;

        /*
         * A pending RTC alarm must be handled even when another wake source
         * woke the RP2350 first. Otherwise the alarm may remain unprocessed.
         */
        if (!rtc_alarm_armed && rtc_alarm_pending) {
            rtc_clear_alarm_flag();
            rtc_alarm_pending = false;
        }
        if (rtc_alarm_armed && ((wake_flags & WAKEUP_SOURCE_RTC) || rtc_alarm_pending)) {
            if (dst_configured_alarm_ready(false)) {
                debug_log("RTC scheduled action is due.\n");
                rtc_alarm_occuried_callback();
                dst_action_dispatched = true;
                schedule_mark_processed_this_boot();
            } else {
                debug_log("Ignore RTC alarm that is not due on the continuous timeline.\n");
            }
            rtc_clear_alarm_flag();

        } else if (wake_flags & WAKEUP_SOURCE_BUTTON) {
            debug_log("Woke up by button.\n");
            request_startup(ACTION_REASON_BUTTON_CLICK);
        } else if ((wake_flags & WAKEUP_SOURCE_TS) ||
                   hibernate_ts_alert_status >= 0) {
            debug_log("Woke up by temperature alert.\n");
            ts_process_captured_alert(hibernate_ts_alert_status);
        } else if ((wake_flags & WAKEUP_SOURCE_TIMER) && !dst_timer_wakeup) {
            //debug_log("Woke up by pulse timer.\n");
            uint8_t task_time = rpi_off_intermittent_task();
            sleep_ms(task_time);
        
            if (can_vin_turn_on_rpi()
                && !can_cur_time_turn_off_rpi()
                && !can_temperature_turn_off_rpi()) {
                request_startup(ACTION_REASON_VIN_RECOVER);
            } else {
                // Do not expose USB MSC/CDC again for timer-only pulse wake.
                // Re-enter POWMAN hibernation before board_init()/tud_init().
                hibernate_skip_usb_grace();
                int rc = hibernate_enter();
                if (rc != PICO_OK) {
                    pulse_hibernate_failed = true;
                    debug_log("Failed to re-enter hibernation after pulse wake: %d (block_flags=0x%08lx)\n",
                              rc, (unsigned long)hibernate_get_block_flags());
                    if (recover_rtc_alarm_during_pulse_wake("hibernate rejected", wake_flags)) {
                        dst_action_dispatched = true;
                    }
                }
            }
        }
    } else if (rtc_is_alarm_pending()) {
        /*
         * There is no valid hibernation context, so the pending RTC alarm
         * cannot be associated reliably with a saved scheduled action.
         */
        debug_log("Clear stale RTC alarm flag after non-hibernation startup.\n");
        rtc_clear_alarm_flag();
    }
    
    if (dst_changed) {
        if (!dst_action_dispatched && dst_configured_alarm_ready(true)) {
            debug_log("DST transition reached a scheduled action.\n");
            rtc_alarm_occuried_callback();
            dst_action_dispatched = true;
            schedule_mark_processed_this_boot();
        }
        if (!dst_action_dispatched) {
            if (!load_script(true)) {
                load_and_schedule_alarm(current_rpi_state == STATE_OFF ||
                                        current_rpi_state == STATE_STOPPING);
            }
        }
        /* Complete deferred alarm programming and POWMAN synchronization
         * before the DST timer wake can return directly to hibernation. */
        sleep_ms(120);
        rtc_process_pending_alarm_conf();
        rtc_process_pending_powman_sync();
    }

    if (dst_timer_wakeup && !dst_action_dispatched &&
        current_rpi_state == STATE_OFF) {
        hibernate_skip_usb_grace();
        int rc = hibernate_enter();
        if (rc != PICO_OK) {
            debug_log("Failed to re-enter hibernation after DST wake: %d\n", rc);
        }
    }

    watchdog_enable(WP5_HW_WATCHDOG_TIMEOUT_MS, true);

    board_init();
    tud_init(BOARD_TUD_RHPORT);

    action_scheduler_process_task();

    bool auto_start = false;
	const char * reason = NULL;

    // If device is newly powered and "Default ON" is configured, arm non-blocking startup countdown
	uint8_t default_on = conf_get(CONF_DEFAULT_ON_DELAY);
	if (!resumed_from_hibernate && !warm_reboot_was_handoff() && default_on != 255 && current_rpi_state == STATE_OFF) {
		action_scheduler_arm_default_on(default_on);
	}

    // A pulse wake can reach its RTC alarm just after the failed sleep check.
    // Check once more before a script reload could discard the due startup.
    if (pulse_hibernate_failed && !dst_action_dispatched &&
        current_rpi_state == STATE_OFF &&
        recover_rtc_alarm_during_pulse_wake("before script reload", initial_wake_flags)) {
        dst_action_dispatched = true;
    }

    // Process schedule script or schedule shutdown as per configuration
    if (!schedule_was_processed_this_boot()) {
        if (!load_script(true)) {
            load_and_schedule_alarm(current_rpi_state == STATE_OFF || current_rpi_state == STATE_STOPPING);
        }
    }

    // Arm a callback for the next DST event while the MCU stays awake.
    dst_schedule_active_check();

    // Keep checking voltage
    action_scheduler_start_voltage_check();

    // Main loop
    while (true) {
        watchdog_update();
        tud_task();
        usb_msc_process_task();
        i2c_process_pending_admin_command();  // Process deferred admin commands (FS ops outside I2C IRQ)
        warm_reboot_tbyb_process_task();      // Roll back cleanly if TBYB update is uncommitted at 15 s
        ota_process_task();                   // Auto-abort abandoned OTA sessions after 60 s
        power_process_task();                 // Process deferred power-cycle restarts outside timer IRQ
        button_process_task();                // Process deferred button callbacks outside GPIO/timer IRQ
        if (ts_take_gpio_alert()) {
            ts_process_alert();
        }
        action_scheduler_process_task();      // Process deferred alarm, temp retry, and voltage polling tasks
        bool transfer_active = i2c_is_file_transfer_active();
        if (!transfer_active) {
            rtc_process_pending_alarm_conf();  // Process deferred alarm configurations
            rtc_process_pending_powman_sync(); // Process coalesced POWMAN syncs outside I2C1 ISR
        }
        if (rtc_take_gpio_alarm()) {
            bool changed = dst_process_due_transition();
            if (dst_configured_alarm_ready(false)) {
                rtc_alarm_occuried_callback();
            } else {
                if (!load_script(true)) {
                    load_and_schedule_alarm(current_rpi_state == STATE_OFF ||
                                            current_rpi_state == STATE_STOPPING);
                }
            }
            rtc_clear_alarm_flag();
            if (changed) dst_schedule_active_check();
        }
        if (dst_active_check_due()) {
            bool changed = dst_process_due_transition();
            if (changed) {
                if (dst_configured_alarm_ready(true)) {
                    rtc_alarm_occuried_callback();
                } else if (!load_script(true)) {
                    load_and_schedule_alarm(current_rpi_state == STATE_OFF ||
                                            current_rpi_state == STATE_STOPPING);
                }
            }
            dst_schedule_active_check();
        }
        process_log_task();
        process_conf_task();
		if (!factory_reset_pending && conf_get(CONF_BOOTSEL_FTY_RST)) {
			check_bootsel_button_gated(i2c_is_file_transfer_active() || ota_is_active(), NULL, NULL, bootsel_long_pressed_callback);
		}
        if (current_rpi_state == STATE_OFF) {
            // Let the deferred writer retry before another forced sleep attempt.
            if (!rtc_has_pending_alarm_conf() &&
                !rtc_has_pending_powman_sync() &&
                !action_scheduler_has_pending_startup() &&
                (hibernate_is_forced_entry_requested() || hibernate_can_enter())) {
    		    debug_log("Entering hibernation...\n");
                int rc = hibernate_enter();
                if (rc != PICO_OK) {
                    debug_log("Failed to enter hibernation: %d\n", rc);
                }
            }
        }
    }
}
