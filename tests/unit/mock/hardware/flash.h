#ifndef MOCK_HARDWARE_FLASH_H
#define MOCK_HARDWARE_FLASH_H

#include <stddef.h>
#include <stdint.h>

#define FLASH_SECTOR_SIZE 4096u
#ifdef WP5_TEST_FLASH_XIP
extern uint8_t mock_flash_mem[];
#define XIP_BASE          ((uintptr_t)mock_flash_mem)
#define XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE ((uintptr_t)mock_flash_mem)
#else
#ifndef XIP_BASE
#define XIP_BASE          0x10000000u
#endif
#ifndef XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE
#define XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE 0x1c000000u
#endif
#endif

void flash_range_erase(uint32_t flash_offs, size_t count);
void flash_range_program(uint32_t flash_offs, const uint8_t *data, size_t count);

#endif
