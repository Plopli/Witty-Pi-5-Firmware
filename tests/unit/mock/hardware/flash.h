#ifndef MOCK_HARDWARE_FLASH_H
#define MOCK_HARDWARE_FLASH_H

#include <stddef.h>
#include <stdint.h>

#define FLASH_SECTOR_SIZE 4096u
#define XIP_BASE          0x10000000u

void flash_range_erase(uint32_t flash_offs, size_t count);
void flash_range_program(uint32_t flash_offs, const uint8_t *data, size_t count);

#endif
