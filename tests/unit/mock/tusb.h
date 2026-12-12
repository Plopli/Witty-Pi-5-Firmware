#ifndef MOCK_TUSB_H
#define MOCK_TUSB_H

#include <stdbool.h>
#include <stdint.h>

#define SCSI_SENSE_NOT_READY       0x02u
#define SCSI_SENSE_ILLEGAL_REQUEST 0x05u

bool tud_init(uint8_t rhport);
void tud_task(void);
bool tud_connect(void);
bool tud_disconnect(void);
bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject);
bool tud_msc_set_sense(uint8_t lun, uint8_t sense_key, uint8_t add_sense_code, uint8_t add_sense_qualifier);

#endif
