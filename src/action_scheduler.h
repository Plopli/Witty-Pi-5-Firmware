#ifndef _ACTION_SCHEDULER_H_
#define _ACTION_SCHEDULER_H_

#include <stdbool.h>
#include <stdint.h>

/**
 * Initialize deferred scheduled/periodic action state
 */
void action_scheduler_init(void);

/**
 * Start the periodic 1-second voltage polling timer
 */
void action_scheduler_start_voltage_check(void);

/**
 * Process deferred scheduled alarm, temperature retry, and voltage polling tasks
 * outside timer IRQ context (call from main loop)
 */
void action_scheduler_process_task(void);

/**
 * Arm a non-blocking "Default ON" startup countdown (255=disabled, 0=immediate)
 */
void action_scheduler_arm_default_on(uint8_t delay_seconds);

/**
 * Check whether an RTC startup alarm countdown or dispatch is pending
 *
 * @return true while waiting for a scheduled startup alarm to run
 */
bool action_scheduler_has_pending_startup(void);

/**
 * Schedule startup/shutdown action after an RTC alarm occurs
 */
void rtc_alarm_occuried_callback(void);

/**
 * Perform temperature-triggered startup/shutdown action
 *
 * @param action TEMP_ACTION_* value
 * @param below true for below-temperature alert, false for over-temperature
 * @param retry true if invoked from postponed retry timer
 */
void perform_temp_action(uint8_t action, bool below, bool retry);

/**
 * Callback when temperature drops below threshold
 */
void ts_below_temperature_callback(void);

/**
 * Callback when temperature rises over threshold
 */
void ts_over_temperature_callback(void);

#endif
