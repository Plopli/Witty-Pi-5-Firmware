#ifndef _OTA_H_
#define _OTA_H_

#include <stdbool.h>
#include <stdint.h>

#define OTA_BEGIN_FRAME_SIZE        48u
#define OTA_PROTO_VERSION           1u
#define OTA_FLAG_REQUIRE_TBYB       0x0001u
#define OTA_MAX_PAGES               256u
#define OTA_PAGE_SIZE               4096u
#define OTA_MIN_IMAGE_SIZE          256u
#define OTA_INACTIVITY_TIMEOUT_US   60000000ULL
#define OTA_APPLY_ACK_DELAY_MS      50u
#define WP5_XIP_BOOT_BASE           0x10000000u

typedef enum {
    OTA_STATE_IDLE = 0,
    OTA_STATE_RECEIVING = 1,
    OTA_STATE_VERIFIED = 2
} ota_state_t;

typedef struct {
    bool partitioned;
    int8_t active_slot;
    int8_t target_slot;
    uint32_t target_start;
    uint32_t target_size;
    bool tbyb_pending;
} ota_layout_t;

void ota_init(void);
void ota_query_layout(ota_layout_t *out);
bool ota_is_active(void);
bool ota_is_page_streaming(void);
ota_state_t ota_get_state(void);
void ota_process_task(void);

uint8_t ota_handle_info(void);
uint8_t ota_handle_begin(void);
uint8_t ota_handle_write_page(void);
uint8_t ota_handle_verify(void);
uint8_t ota_handle_apply(void);
uint8_t ota_handle_commit(void);
uint8_t ota_handle_abort(void);

#endif
