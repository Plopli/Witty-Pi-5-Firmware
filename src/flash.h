#ifndef _FLASH_H_
#define _FLASH_H_

#include <ctype.h>
#include <math.h>
#include <hardware/flash.h>
#include <hardware/sync.h>
#include <pico/stdlib.h>
#include <stdio.h>
#include <string.h>


// FAT logical sector size: 512 bytes
// FAT cluster size: 8 sectors = 4096 bytes (same as FLASH_SECTOR_SIZE)

#define FLASH_FAT_OFFSET       0x1F0000
#define FLASH_OTA_MIN_OFFSET   0x2000u

#define FAT_BLOCK_NUM          28672  // 14MB
#define FAT_BLOCK_SIZE         512

#if defined(PICO_RP2350) && !defined(WP5_TEST_FLASH_XIP) && !defined(XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE)
#error "XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE is required on RP2350"
#endif

#ifdef XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE
#define WP5_FLASH_READ_BASE XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE
#else
#define WP5_FLASH_READ_BASE XIP_BASE
#endif


/**
 * Write 4k sector into flash
 * 
 * @param offset The sector offset
 * @param b0 Pointer to block0
 * @param b1 Pointer to block1
 * @param b2 Pointer to block2
 * @param b3 Pointer to block3
 * @param b4 Pointer to block4
 * @param b5 Pointer to block5
 * @param b6 Pointer to block6
 * @param b7 Pointer to block7
 * @return number of written bytes
 */
int flash_write_4k_sector(int offset, uint8_t *b0, uint8_t *b1, uint8_t *b2, uint8_t *b3, uint8_t *b4, uint8_t *b5, uint8_t *b6, uint8_t *b7);

/**
 * Initialize FatFS for flash
 */
void flash_fatfs_init(void);


/**
 * Read specific block into buffer
 * 
 * @param block The block offset
 * @param buffer Pointer to buffer
 * @param buffer_size Size of buffer
 * @return true if read succeed
 */
bool flash_fatfs_read(int block, uint8_t *buffer, size_t buffer_size);


/**
 * Read from specific block plus byte offset into buffer
 *
 * @param block The block offset
 * @param offset The byte offset within/beyond block
 * @param buffer Pointer to buffer
 * @param buffer_size Size of buffer
 * @return true if read succeed, false on invalid range or arguments
 */
bool flash_fatfs_read_offset(uint32_t block, uint32_t offset, uint8_t *buffer, size_t buffer_size);


/**
 * Write data in buffer to specific block
 * 
 * @param block The block offset
 * @param buffer Pointer to buffer
 * @param buffer_size Size of buffer
 * @return true if write succeed
 */
bool flash_fatfs_write(int block, uint8_t *buffer, size_t buffer_size);


/**
 * Write data in buffer to specific block plus byte offset
 *
 * @param block The block offset
 * @param offset The byte offset within/beyond block
 * @param buffer Pointer to buffer
 * @param buffer_size Size of buffer
 * @return true if write succeed, false on invalid range or arguments
 */
bool flash_fatfs_write_offset(uint32_t block, uint32_t offset, const uint8_t *buffer, size_t buffer_size);

/**
 * Erase and program a raw 4 KiB flash sector within the OTA A/B slot region
 * ([FLASH_OTA_MIN_OFFSET, FLASH_FAT_OFFSET)).
 * Pauses external I2C1, disables USB stdio, feeds watchdog, and masks IRQs.
 *
 * @param flash_offset 4 KiB-aligned raw storage offset
 * @param data_4k Pointer to 4096 bytes to write
 * @return true on success, false if arguments or bounds are invalid
 */
bool flash_write_4k_sector_raw(uint32_t flash_offset, const uint8_t *data_4k);

/**
 * Safely call RP2350 BootROM rom_explicit_buy() to commit a TBYB update.
 * Pauses external I2C1, disables USB stdio, and feeds watchdog. Does NOT
 * mask interrupts externally because rom_explicit_buy() uses flash_safe_execute().
 *
 * @return BootROM return code (0 / BOOTROM_OK on success)
 */
int flash_explicit_buy_safe(void);


#endif
