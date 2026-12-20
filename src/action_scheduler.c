#include <hardware/sync.h>
#include <pico/time.h>

#include "action_scheduler.h"
#include "conf.h"
#include "i2c.h"
#include "log.h"
#include "main.h"
#include "power.h"
#include "rtc.h"
#include "ts.h"
#include "util.h"

#define VOLTAGE_CHECK_INTERVAL_US   1000000
#define ACTION_RETRY_INTERVAL_US    60000000

static alarm_id_t shutdown_alarm_id = -1;
static alarm_id_t startup_alarm_id = -1;
static alarm_id_t postponed_action_alarm_id = -1;
static alarm_id_t voltage_check_alarm_id = -1;

static volatile bool shutdown_alarm_due = false;
static volatile bool startup_alarm_due = false;
static volatile bool retry_over_temp_due = false;
static volatile bool retry_below_temp_due = false;
static volatile bool voltage_check_due = false;
static bool default_on_pending = false;
static absolute_time_t default_on_deadline;

static int64_t shutdown_alarm_callback(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (shutdown_alarm_id == id) {
        shutdown_alarm_id = -1;
        shutdown_alarm_due = true;
    }
    return 0;
}

static int64_t startup_alarm_callback(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (startup_alarm_id == id || postponed_action_alarm_id == id) {
        if (startup_alarm_id == id) {
            startup_alarm_id = -1;
        }
        if (postponed_action_alarm_id == id) {
            postponed_action_alarm_id = -1;
        }
        startup_alarm_due = true;
    }
    return 0;
}

static int64_t retry_over_temp_startup_callback(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (postponed_action_alarm_id == id) {
        postponed_action_alarm_id = -1;
        retry_over_temp_due = true;
    }
    return 0;
}

static int64_t retry_below_temp_startup_callback(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (postponed_action_alarm_id == id) {
        postponed_action_alarm_id = -1;
        retry_below_temp_due = true;
    }
    return 0;
}

static int64_t voltage_check_callback(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (voltage_check_alarm_id != id) {
        return 0;
    }
    voltage_check_due = true;
    return VOLTAGE_CHECK_INTERVAL_US;
}

void action_scheduler_init(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    alarm_id_t old_shutdown = shutdown_alarm_id;
    alarm_id_t old_startup = startup_alarm_id;
    alarm_id_t old_postponed = postponed_action_alarm_id;
    alarm_id_t old_voltage = voltage_check_alarm_id;

    shutdown_alarm_id = -1;
    startup_alarm_id = -1;
    postponed_action_alarm_id = -1;
    voltage_check_alarm_id = -1;

    shutdown_alarm_due = false;
    startup_alarm_due = false;
    retry_over_temp_due = false;
    retry_below_temp_due = false;
    voltage_check_due = false;
    default_on_pending = false;
    restore_interrupts(irq_state);

    if (old_shutdown >= 0) cancel_alarm(old_shutdown);
    if (old_startup >= 0) cancel_alarm(old_startup);
    if (old_postponed >= 0) cancel_alarm(old_postponed);
    if (old_voltage >= 0) cancel_alarm(old_voltage);
}

void action_scheduler_start_voltage_check(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    alarm_id_t old_voltage = voltage_check_alarm_id;
    voltage_check_alarm_id = -1;
    voltage_check_due = false;
    restore_interrupts(irq_state);

    if (old_voltage >= 0) {
        cancel_alarm(old_voltage);
    }

    uint32_t arm_irq = save_and_disable_interrupts();
    alarm_id_t id = add_alarm_in_us(VOLTAGE_CHECK_INTERVAL_US, voltage_check_callback, NULL, true);
    voltage_check_alarm_id = (id > 0) ? id : -1;
    restore_interrupts(arm_irq);
}

void action_scheduler_arm_default_on(uint8_t delay_seconds) {
    if (delay_seconds == 255 || current_rpi_state != STATE_OFF) {
        default_on_pending = false;
        return;
    }
    if (delay_seconds == 0) {
        default_on_pending = false;
        debug_log("Raspberry Pi is turned on because \"Default ON\" is set.\n");
        request_startup(ACTION_REASON_POWER_CONNECTED);
        return;
    }
    default_on_pending = true;
    default_on_deadline = make_timeout_time_ms((uint32_t)delay_seconds * 1000u);
}

bool action_scheduler_has_pending_startup(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    bool pending = (startup_alarm_id >= 0) || startup_alarm_due || default_on_pending;
    restore_interrupts(irq_state);
    return pending;
}

void rtc_alarm_occuried_callback(void) {
    uint8_t type = rtc_get_alarm_type();
    if (type == ALARM_TYPE_SHUTDOWN) {
        int seconds = bcd_to_dec(conf_get(CONF_ALARM2_SECOND));
        debug_log("Will shutdown in %d second.\n", seconds);

        uint32_t irq_state = save_and_disable_interrupts();
        alarm_id_t old_startup = startup_alarm_id;
        alarm_id_t old_postponed = postponed_action_alarm_id;
        alarm_id_t old_shutdown = shutdown_alarm_id;
        startup_alarm_id = -1;
        postponed_action_alarm_id = -1;
        shutdown_alarm_id = -1;
        startup_alarm_due = false;
        shutdown_alarm_due = (seconds <= 0);
        retry_over_temp_due = false;
        retry_below_temp_due = false;
        restore_interrupts(irq_state);

        if (old_startup >= 0) cancel_alarm(old_startup);
        if (old_postponed >= 0) cancel_alarm(old_postponed);
        if (old_shutdown >= 0) cancel_alarm(old_shutdown);
        if (seconds > 0) {
            uint32_t arm_irq = save_and_disable_interrupts();
            alarm_id_t id = add_alarm_in_us((int64_t)seconds * 1000000, shutdown_alarm_callback, NULL, true);
            if (id > 0) {
                shutdown_alarm_id = id;
            } else {
                /* id == 0 (already due) or < 0 (alarm pool exhausted): fire immediately rather than dropping */
                shutdown_alarm_id = -1;
                shutdown_alarm_due = true;
            }
            restore_interrupts(arm_irq);
        }
    } else if (type == ALARM_TYPE_STARTUP) {
        int seconds = bcd_to_dec(conf_get(CONF_ALARM1_SECOND));
        debug_log("Will startup in %d second.\n", seconds);

        uint32_t irq_state = save_and_disable_interrupts();
        alarm_id_t old_shutdown = shutdown_alarm_id;
        alarm_id_t old_postponed = postponed_action_alarm_id;
        alarm_id_t old_startup = startup_alarm_id;
        shutdown_alarm_id = -1;
        postponed_action_alarm_id = -1;
        startup_alarm_id = -1;
        shutdown_alarm_due = false;
        startup_alarm_due = (seconds <= 0);
        retry_over_temp_due = false;
        retry_below_temp_due = false;
        restore_interrupts(irq_state);

        if (old_shutdown >= 0) cancel_alarm(old_shutdown);
        if (old_postponed >= 0) cancel_alarm(old_postponed);
        if (old_startup >= 0) cancel_alarm(old_startup);
        if (seconds > 0) {
            uint32_t arm_irq = save_and_disable_interrupts();
            alarm_id_t id = add_alarm_in_us((int64_t)seconds * 1000000, startup_alarm_callback, NULL, true);
            if (id > 0) {
                startup_alarm_id = id;
            } else {
                /* id == 0 (already due) or < 0 (alarm pool exhausted): fire immediately rather than dropping */
                startup_alarm_id = -1;
                startup_alarm_due = true;
            }
            restore_interrupts(arm_irq);
        }
    } else {
        debug_log("Alarm occurs in wrong state: rpi_state=%d, alarm_type=%d\n", current_rpi_state, type);
    }
}

void perform_temp_action(uint8_t action, bool below, bool retry) {
    if (action == TEMP_ACTION_STARTUP) {
        if (current_rpi_state == STATE_ON || current_rpi_state == STATE_STARTING) {
            debug_log("%s-temperature startup is ignored because Raspberry Pi is already on.\n",
                      below ? "Below" : "Over");
            return;
        }
        bool vin_cond = !can_vin_turn_off_rpi();
        bool time_cond = !can_cur_time_turn_off_rpi();
        bool state_cond = current_rpi_state == STATE_OFF;
        if (vin_cond && time_cond && state_cond) {
            debug_log("%s-temperature startup %s.\n", below ? "Below" : "Over", retry ? "succeeds with retry" : "occurs");
            request_startup(below ? ACTION_REASON_BELOW_TEMPERATURE : ACTION_REASON_OVER_TEMPERATURE);
        } else {
            debug_log("%s-temperature startup is postponed %s(reason: %s%s%s).\n",
                      below ? "Below" : "Over",
                      retry ? "again " : "",
                      vin_cond ? "" : "Vin",
                      time_cond ? "" : "schedule",
                      state_cond ? "" : "RPi state");
            uint32_t irq_state = save_and_disable_interrupts();
            alarm_id_t old_postponed = postponed_action_alarm_id;
            postponed_action_alarm_id = -1;
            retry_below_temp_due = false;
            retry_over_temp_due = false;
            restore_interrupts(irq_state);

            if (old_postponed >= 0) cancel_alarm(old_postponed);
            uint32_t arm_irq = save_and_disable_interrupts();
            alarm_id_t id = add_alarm_in_us(
                ACTION_RETRY_INTERVAL_US,
                below ? retry_below_temp_startup_callback : retry_over_temp_startup_callback,
                NULL,
                true
            );
            postponed_action_alarm_id = (id > 0) ? id : -1;
            restore_interrupts(arm_irq);
        }
    } else if (action == TEMP_ACTION_SHUTDOWN) {
        debug_log("%s-temperature shutdown occurs.\n", below ? "Below" : "Over");
        request_shutdown(false, below ? ACTION_REASON_BELOW_TEMPERATURE : ACTION_REASON_OVER_TEMPERATURE);
    }
}

void ts_below_temperature_callback(void) {
    perform_temp_action(conf_get(CONF_BELOW_TEMP_ACTION), true, false);
}

void ts_over_temperature_callback(void) {
    perform_temp_action(conf_get(CONF_OVER_TEMP_ACTION), false, false);
}

void action_scheduler_process_task(void) {
    bool defer_voltage = i2c_is_file_transfer_active();

    uint32_t irq_state = save_and_disable_interrupts();
    bool do_shutdown = shutdown_alarm_due;
    bool do_startup = startup_alarm_due;
    bool do_retry_over = retry_over_temp_due;
    bool do_retry_below = retry_below_temp_due;
    bool do_voltage = !defer_voltage && voltage_check_due;

    shutdown_alarm_due = false;
    startup_alarm_due = false;
    retry_over_temp_due = false;
    retry_below_temp_due = false;
    if (do_voltage) {
        voltage_check_due = false;
    }
    restore_interrupts(irq_state);

    if (do_shutdown) {
        debug_log("Scheduled shutdown is due.\n");
        request_shutdown(false, ACTION_REASON_ALARM2);
    }

    if (do_startup) {
        debug_log("Scheduled startup is due.\n");
        bool vin_cond = !can_vin_turn_off_rpi();
        bool temp_cond = !can_temperature_turn_off_rpi();
        if (vin_cond && temp_cond) {
            request_startup(ACTION_REASON_ALARM1);
        } else {
            debug_log("Scheduled startup is postponed due to %s.\n",
                      vin_cond ? (temp_cond ? "nothing" : "temperature") : (temp_cond ? "Vin" : "Vin and temperature"));
            uint32_t inner_irq = save_and_disable_interrupts();
            alarm_id_t old_postponed = postponed_action_alarm_id;
            postponed_action_alarm_id = -1;
            restore_interrupts(inner_irq);
            if (old_postponed >= 0) cancel_alarm(old_postponed);
            uint32_t arm_irq = save_and_disable_interrupts();
            alarm_id_t id = add_alarm_in_us(ACTION_RETRY_INTERVAL_US, startup_alarm_callback, NULL, true);
            postponed_action_alarm_id = (id > 0) ? id : -1;
            restore_interrupts(arm_irq);
        }
    }

    if (do_retry_over) {
        perform_temp_action(TEMP_ACTION_STARTUP, false, true);
    }

    if (do_retry_below) {
        perform_temp_action(TEMP_ACTION_STARTUP, true, true);
    }

    if (default_on_pending) {
        if (current_rpi_state != STATE_OFF) {
            default_on_pending = false;
        } else if (time_reached(default_on_deadline)) {
            default_on_pending = false;
            debug_log("Raspberry Pi is turned on because \"Default ON\" is set.\n");
            request_startup(ACTION_REASON_POWER_CONNECTED);
        }
    }

    if (do_voltage) {
        if (power_source_polling() == POWER_RECOVER_STARTUP) {
            uint32_t inner_irq = save_and_disable_interrupts();
            alarm_id_t old_postponed = postponed_action_alarm_id;
            postponed_action_alarm_id = -1;
            retry_over_temp_due = false;
            retry_below_temp_due = false;
            restore_interrupts(inner_irq);
            if (old_postponed >= 0) cancel_alarm(old_postponed);
        }
    }
}
