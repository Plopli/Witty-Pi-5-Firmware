#ifndef MOCK_TUSB_H
#define MOCK_TUSB_H

#include <stdbool.h>
#include <stdint.h>

bool tud_init(uint8_t rhport);
void tud_task(void);
bool tud_disconnect(void);
bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject);

#endif
