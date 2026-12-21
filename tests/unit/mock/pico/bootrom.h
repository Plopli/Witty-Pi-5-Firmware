#ifndef MOCK_PICO_BOOTROM_H
#define MOCK_PICO_BOOTROM_H

#include <stdint.h>

#define BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING 0x1u
#define BOOTROM_ERROR_NOT_FOUND               (-16)
#define PT_INFO_PARTITION_LOCATION_AND_FLAGS  0x0010u
#define PT_INFO_SINGLE_PARTITION              0x8000u

typedef struct {
    union {
        struct {
            int8_t diagnostic_partition_index;
            uint8_t boot_type;
            int8_t partition;
            uint8_t tbyb_and_update_info;
        };
        uint32_t boot_word;
    };
    uint32_t boot_diagnostic;
    uint32_t reboot_params[2];
} boot_info_t;

int rom_get_boot_info(boot_info_t *info);
int rom_reboot(uint32_t flags, uint32_t delay_ms, uint32_t p0, uint32_t p1);
int rom_explicit_buy(uint8_t *buffer, uint32_t buffer_size);
int rom_get_partition_table_info(uint32_t *out_buffer, uint32_t out_buffer_word_size, uint32_t partition_and_flags);
int rom_get_b_partition(uint32_t pi_a);

#endif
