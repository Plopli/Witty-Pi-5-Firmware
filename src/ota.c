#include "ota.h"

#include <stdio.h>
#include <string.h>

#include <pico/stdlib.h>
#include <boot/picobin.h>
#include <boot/picoboot_constants.h>
#include <hardware/watchdog.h>
#include <pico/bootrom.h>

#include "conf.h"
#include "file_admin.h"
#include "flash.h"
#include "i2c.h"
#include "log.h"
#include "main.h"
#include "ota_crypto.h"
#include "power.h"
#include "product.h"
#include "rtc.h"
#include "usb_msc_device.h"
#include "warm_reboot.h"

#define OTA_MAX_PARTITIONS          16u
#define OTA_BITMAP_BYTES            (OTA_MAX_PAGES / 8u)
#define OTA_SHA_CHUNK_BYTES         16384u
#define OTA_SRAM_BASE               0x20000000u
#define OTA_SRAM_END                0x20082000u
#define OTA_XIP_END                 0x11000000u

typedef struct {
    ota_state_t state;
    ota_layout_t layout;
    uint16_t flags;
    uint32_t image_size;
    uint16_t total_pages;
    uint8_t expected_sha256[OTA_SHA256_DIGEST_SIZE];
    uint8_t page_bitmap[OTA_BITMAP_BYTES];
    uint64_t last_activity_us;
} ota_session_t;

static ota_session_t ota_session = {0};
static uint8_t ota_sector_buf[OTA_PAGE_SIZE];

static inline uint16_t load_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t load_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void ota_session_reset(void) {
    memset(&ota_session, 0, sizeof(ota_session));
    ota_session.state = OTA_STATE_IDLE;
}

static uint16_t ota_count_written_pages(void) {
    uint16_t count = 0u;
    for (uint16_t i = 0u; i < ota_session.total_pages && i < OTA_MAX_PAGES; i++) {
        if ((ota_session.page_bitmap[i >> 3] & (uint8_t)(1u << (i & 7u))) != 0u) {
            count++;
        }
    }
    return count;
}

static bool ota_all_pages_written(void) {
    if (ota_session.total_pages == 0u || ota_session.total_pages > OTA_MAX_PAGES) {
        return false;
    }
    return ota_count_written_pages() == ota_session.total_pages;
}

static bool ota_read_partition_bounds(uint32_t part_idx, uint32_t *start_out, uint32_t *size_out) {
    uint32_t pt_buf[4] = {0};
    uint32_t query = PT_INFO_PARTITION_LOCATION_AND_FLAGS |
                     PT_INFO_SINGLE_PARTITION |
                     (part_idx << 24);
    int rc = rom_get_partition_table_info(pt_buf, 4u, query);
    if (rc < 3 || (pt_buf[0] & PT_INFO_PARTITION_LOCATION_AND_FLAGS) == 0u) {
        return false;
    }

    uint32_t loc = pt_buf[1];
    uint32_t first_sector = (loc & PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_BITS) >>
                            PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_LSB;
    uint32_t last_sector = (loc & PICOBIN_PARTITION_LOCATION_LAST_SECTOR_BITS) >>
                           PICOBIN_PARTITION_LOCATION_LAST_SECTOR_LSB;
    if (last_sector < first_sector) {
        return false;
    }

    uint32_t start = first_sector * OTA_PAGE_SIZE;
    uint32_t end = (last_sector + 1u) * OTA_PAGE_SIZE;
    if (end <= start) {
        return false;
    }

    *start_out = start;
    *size_out = end - start;
    return true;
}

static bool ota_slot_range_valid(uint32_t start, uint32_t size) {
    if (start < FLASH_OTA_MIN_OFFSET || size < OTA_PAGE_SIZE) {
        return false;
    }
    if (size > OTA_MAX_PAGES * OTA_PAGE_SIZE) {
        return false;
    }
    if (start > FLASH_FAT_OFFSET || (FLASH_FAT_OFFSET - start) < size) {
        return false;
    }
    return true;
}

void ota_init(void) {
    ota_session_reset();
}

void ota_query_layout(ota_layout_t *out) {
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->active_slot = -1;
    out->target_slot = -1;
    out->tbyb_pending = warm_reboot_tbyb_is_pending();

    boot_info_t info;
    memset(&info, 0, sizeof(info));
    if (rom_get_boot_info(&info) <= 0 || info.partition < 0 || info.partition >= (int8_t)OTA_MAX_PARTITIONS) {
        return;
    }

    int8_t active = info.partition;
    int target = rom_get_b_partition((uint32_t)active);
    if (target < 0) {
        /* We may be running from Slot B; locate its owning Slot A. */
        for (uint32_t cand = 0u; cand < OTA_MAX_PARTITIONS; cand++) {
            if ((int8_t)cand == active) {
                continue;
            }
            if (rom_get_b_partition(cand) == (int)active) {
                target = (int)cand;
                break;
            }
        }
    }

    if (target < 0 || target == (int)active || target >= (int)OTA_MAX_PARTITIONS) {
        return;
    }

    uint32_t active_start = 0u, active_size = 0u;
    uint32_t target_start = 0u, target_size = 0u;
    if (!ota_read_partition_bounds((uint32_t)active, &active_start, &active_size) ||
        !ota_read_partition_bounds((uint32_t)target, &target_start, &target_size)) {
        return;
    }

    if (!ota_slot_range_valid(active_start, active_size) ||
        !ota_slot_range_valid(target_start, target_size)) {
        return;
    }

    uint32_t active_end = active_start + active_size;
    uint32_t target_end = target_start + target_size;
    if (!(active_end <= target_start || target_end <= active_start)) {
        return;
    }

    out->partitioned = true;
    out->active_slot = active;
    out->target_slot = (int8_t)target;
    out->target_start = target_start;
    out->target_size = target_size;
}

bool ota_is_active(void) {
    return ota_session.state != OTA_STATE_IDLE;
}

bool ota_is_page_streaming(void) {
    return ota_is_active() && i2c_is_raw_burst_active();
}

ota_state_t ota_get_state(void) {
    return ota_session.state;
}

void ota_process_task(void) {
    if (ota_session.state == OTA_STATE_IDLE) {
        return;
    }
    uint64_t now_us = time_us_64();
    if (now_us >= ota_session.last_activity_us &&
        (now_us - ota_session.last_activity_us) >= OTA_INACTIVITY_TIMEOUT_US) {
        ota_session_reset();
        i2c_reset_upload_buffer();
        debug_log("OTA session timed out; aborted\n");
    }
}

static const char *ota_state_str(ota_state_t state) {
    switch (state) {
        case OTA_STATE_RECEIVING: return "receiving";
        case OTA_STATE_VERIFIED:  return "verified";
        default:                  return "idle";
    }
}

uint8_t ota_handle_info(void) {
    ota_layout_t layout;
    ota_query_layout(&layout);
    i2c_reset_upload_buffer();

    char json[256];
    int n = snprintf(
        json,
        sizeof(json),
        "{\"partitioned\":%u,\"active_slot\":%d,\"target_slot\":%d,"
        "\"tbyb_pending\":%u,\"slot_size\":%lu,\"product_id\":%u,"
        "\"ota_state\":\"%s\",\"written_pages\":%u,\"total_pages\":%u}",
        layout.partitioned ? 1u : 0u,
        (int)layout.active_slot,
        (int)layout.target_slot,
        layout.tbyb_pending ? 1u : 0u,
        (unsigned long)layout.target_size,
        (unsigned int)FIRMWARE_ID,
        ota_state_str(ota_session.state),
        (unsigned int)ota_count_written_pages(),
        (unsigned int)ota_session.total_pages);
    if (n < 0 || (size_t)n >= sizeof(json)) {
        return ADMIN_STATUS_IO_ERROR;
    }

    return file_admin_stage_memory_download((const uint8_t *)json, (size_t)n);
}

uint8_t ota_handle_begin(void) {
    uint8_t frame[OTA_BEGIN_FRAME_SIZE];
    bool overflow = i2c_is_upload_buffer_overflowed();
    size_t len = i2c_get_upload_buffer_len();
    const uint8_t *upload_buf = i2c_get_upload_buffer();
    if (!overflow && upload_buf != NULL && len == OTA_BEGIN_FRAME_SIZE) {
        memcpy(frame, upload_buf, OTA_BEGIN_FRAME_SIZE);
    }
    i2c_reset_upload_buffer();

    if (overflow || upload_buf == NULL || len != OTA_BEGIN_FRAME_SIZE) {
        return ADMIN_STATUS_INVALID_PACKET;
    }

    if (memcmp(frame, "WOTA", 4u) != 0) {
        return ADMIN_STATUS_INVALID_PACKET;
    }
    if (frame[4] != OTA_PROTO_VERSION) {
        return ADMIN_STATUS_INVALID_PACKET;
    }
    if (ota_crc32(frame, OTA_BEGIN_FRAME_SIZE - 4u) != load_le32(frame + OTA_BEGIN_FRAME_SIZE - 4u)) {
        return ADMIN_STATUS_INVALID_PACKET;
    }

    uint8_t product_id = frame[5];
    uint16_t flags = load_le16(frame + 6u);
    uint32_t image_size = load_le32(frame + 8u);

    if (product_id != FIRMWARE_ID || current_rpi_state != STATE_ON) {
        return ADMIN_STATUS_INVALID_PACKET;
    }

    ota_layout_t layout;
    ota_query_layout(&layout);
    if (!layout.partitioned || layout.tbyb_pending) {
        return ADMIN_STATUS_INVALID_PACKET;
    }

    if (image_size < OTA_MIN_IMAGE_SIZE) {
        return ADMIN_STATUS_INVALID_PACKET;
    }
    uint32_t total_pages = (image_size + OTA_PAGE_SIZE - 1u) / OTA_PAGE_SIZE;
    if (image_size > layout.target_size || total_pages > OTA_MAX_PAGES) {
        return ADMIN_STATUS_FILE_TOO_LARGE;
    }

    usb_msc_ensure_ejected();

    ota_session_reset();
    ota_session.state = OTA_STATE_RECEIVING;
    ota_session.layout = layout;
    ota_session.flags = flags;
    ota_session.image_size = image_size;
    ota_session.total_pages = (uint16_t)total_pages;
    memcpy(ota_session.expected_sha256, frame + 12u, OTA_SHA256_DIGEST_SIZE);
    ota_session.last_activity_us = time_us_64();

    debug_log("OTA begin: slot=%d size=%lu pages=%u\n",
              (int)layout.target_slot,
              (unsigned long)image_size,
              (unsigned int)total_pages);
    return ADMIN_STATUS_OK;
}

uint8_t ota_handle_write_page(void) {
    bool overflow = i2c_is_upload_buffer_overflowed();
    size_t buf_len = i2c_get_upload_buffer_len();
    const uint8_t *buf = i2c_get_upload_buffer();

    if (ota_session.state != OTA_STATE_RECEIVING || overflow || buf == NULL ||
        buf_len < 9u || buf_len > (4u + OTA_PAGE_SIZE + 4u)) {
        i2c_reset_upload_buffer();
        return ADMIN_STATUS_INVALID_PACKET;
    }

    uint16_t page_index = load_le16(buf);
    uint16_t payload_len = load_le16(buf + 2u);
    if (payload_len == 0u || payload_len > OTA_PAGE_SIZE ||
        buf_len != (size_t)payload_len + 8u ||
        page_index >= ota_session.total_pages) {
        i2c_reset_upload_buffer();
        return ADMIN_STATUS_INVALID_PACKET;
    }

    uint32_t expected_len = OTA_PAGE_SIZE;
    if (page_index == (uint16_t)(ota_session.total_pages - 1u)) {
        uint32_t rem = ota_session.image_size % OTA_PAGE_SIZE;
        expected_len = (rem == 0u) ? OTA_PAGE_SIZE : rem;
    }
    if ((uint32_t)payload_len != expected_len) {
        i2c_reset_upload_buffer();
        return ADMIN_STATUS_INVALID_PACKET;
    }

    uint32_t crc_rx = load_le32(buf + 4u + payload_len);
    uint32_t crc_calc = ota_crc32(buf, 4u + payload_len);
    if (crc_calc != crc_rx) {
        i2c_reset_upload_buffer();
        return ADMIN_STATUS_INVALID_PACKET;
    }

    memcpy(ota_sector_buf, buf + 4u, payload_len);
    if (payload_len < OTA_PAGE_SIZE) {
        memset(ota_sector_buf + payload_len, 0xFF, OTA_PAGE_SIZE - payload_len);
    }
    i2c_reset_upload_buffer();

    uint32_t flash_offset = ota_session.layout.target_start +
                            (uint32_t)page_index * OTA_PAGE_SIZE;
    if (!flash_write_4k_sector_raw(flash_offset, ota_sector_buf)) {
        return ADMIN_STATUS_IO_ERROR;
    }

    ota_session.page_bitmap[page_index >> 3] |= (uint8_t)(1u << (page_index & 7u));
    ota_session.last_activity_us = time_us_64();
    i2c_credit_transfer_heartbeat();
    return ADMIN_STATUS_OK;
}

static bool ota_validate_image_header(const uint8_t *slot, uint32_t image_size, bool require_tbyb) {
    uint32_t scan_end = (image_size < OTA_PAGE_SIZE) ? image_size : OTA_PAGE_SIZE;
    if (scan_end < 20u) {
        return false;
    }

    /* Cortex-M33 vector table sanity check */
    uint32_t initial_sp = load_le32(slot);
    uint32_t reset_vec = load_le32(slot + 4u);
    if (initial_sp < OTA_SRAM_BASE || initial_sp > OTA_SRAM_END || (initial_sp & 3u) != 0u) {
        return false;
    }
    if (reset_vec < WP5_XIP_BOOT_BASE || reset_vec >= OTA_XIP_END || (reset_vec & 1u) == 0u) {
        return false;
    }

    /* RP2350 IMAGE_DEF block scan inside first 4 KiB */
    for (uint32_t start = 0u; start + 16u <= scan_end; start += 4u) {
        if (load_le32(slot + start) != PICOBIN_BLOCK_MARKER_START) {
            continue;
        }
        uint32_t pos = start + 4u;
        bool found_image_type = false;
        uint16_t image_type_bits = 0u;

        while (pos + 4u <= scan_end) {
            uint32_t w = load_le32(slot + pos);
            uint8_t type = (uint8_t)(w & 0xFFu);
            if (type == PICOBIN_BLOCK_ITEM_2BS_LAST) {
                if (pos + 12u <= scan_end &&
                    load_le32(slot + pos + 8u) == PICOBIN_BLOCK_MARKER_END &&
                    found_image_type) {
                    if (require_tbyb &&
                        (image_type_bits & PICOBIN_IMAGE_TYPE_EXE_TBYB_BITS) == 0u) {
                        return false;
                    }
                    return true;
                }
                break;
            }

            uint32_t sz_words = ((type & 0x80u) != 0u)
                                    ? ((w >> 8) & 0xFFFFu)
                                    : ((w >> 8) & 0xFFu);
            if (sz_words == 0u || pos + sz_words * 4u > scan_end) {
                break;
            }
            if (type == PICOBIN_BLOCK_ITEM_1BS_IMAGE_TYPE && sz_words == 1u) {
                found_image_type = true;
                image_type_bits = (uint16_t)(w >> 16);
            }
            pos += sz_words * 4u;
        }
    }

    return false;
}

uint8_t ota_handle_verify(void) {
    if (ota_session.state != OTA_STATE_RECEIVING) {
        return ADMIN_STATUS_INVALID_PACKET;
    }
    ota_session.last_activity_us = time_us_64();

    if (!ota_all_pages_written()) {
        return ADMIN_STATUS_INVALID_PACKET;
    }

    const uint8_t *slot = (const uint8_t *)(WP5_FLASH_READ_BASE + ota_session.layout.target_start);

    ota_sha256_ctx_t ctx;
    ota_sha256_init(&ctx);
    uint32_t offset = 0u;
    while (offset < ota_session.image_size) {
        uint32_t remaining = ota_session.image_size - offset;
        uint32_t chunk = (remaining > OTA_SHA_CHUNK_BYTES) ? OTA_SHA_CHUNK_BYTES : remaining;
        ota_sha256_update(&ctx, slot + offset, chunk);
        offset += chunk;
        watchdog_update();
    }

    uint8_t digest[OTA_SHA256_DIGEST_SIZE];
    ota_sha256_final(&ctx, digest);
    if (!ota_sha256_equal(digest, ota_session.expected_sha256)) {
        return ADMIN_STATUS_INVALID_PACKET;
    }

    bool require_tbyb = (ota_session.flags & OTA_FLAG_REQUIRE_TBYB) != 0u;
    if (!ota_validate_image_header(slot, ota_session.image_size, require_tbyb)) {
        return ADMIN_STATUS_INVALID_PACKET;
    }

    ota_session.state = OTA_STATE_VERIFIED;
    debug_log("OTA verify OK: slot=%d size=%lu\n",
              (int)ota_session.layout.target_slot,
              (unsigned long)ota_session.image_size);
    return ADMIN_STATUS_OK;
}

uint8_t ota_handle_apply(void) {
    if (ota_session.state != OTA_STATE_VERIFIED || current_rpi_state != STATE_ON) {
        return ADMIN_STATUS_INVALID_PACKET;
    }

    usb_msc_ensure_ejected();
    conf_sync();
    if (is_log_saving_to_file()) {
        save_logs_to_file();
    }
    rtc_flush_pending_powman_sync();

    i2c_set_admin_context(ADMIN_STATUS_OK);
    for (uint32_t i = 0u; i < OTA_APPLY_ACK_DELAY_MS; i++) {
        watchdog_update();
        busy_wait_us_32(1000u);
    }

    uint32_t update_addr = WP5_XIP_BOOT_BASE + ota_session.layout.target_start;
    warm_reboot_execute(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE, update_addr, 0u, false);

    /* Only reached in host unit tests where warm_reboot_execute() returns. */
    ota_session_reset();
    return ADMIN_STATUS_OK;
}

uint8_t ota_handle_commit(void) {
    if (!warm_reboot_tbyb_is_pending()) {
        return ADMIN_STATUS_OK;
    }

    int rc = flash_explicit_buy_safe();
    if (rc == 0) {
        warm_reboot_tbyb_mark_committed();
        debug_log("OTA TBYB committed (slot=%d)\n", (int)warm_reboot_get_active_partition());
        return ADMIN_STATUS_OK;
    }

    debug_log("OTA TBYB commit failed: %d\n", rc);
    return ADMIN_STATUS_IO_ERROR;
}

uint8_t ota_handle_abort(void) {
    ota_session_reset();
    i2c_reset_upload_buffer();
    debug_log("OTA aborted\n");
    return ADMIN_STATUS_OK;
}
