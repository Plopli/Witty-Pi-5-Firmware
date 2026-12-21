#ifndef _FILE_ADMIN_H_
#define _FILE_ADMIN_H_

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

// Admin status codes for I2C_ADMIN_CONTEXT register
#define ADMIN_STATUS_OK                     0x00
#define ADMIN_STATUS_FILE_NOT_FOUND         0x01
#define ADMIN_STATUS_CANNOT_DELETE_ACTIVE   0x02
#define ADMIN_STATUS_IO_ERROR               0x03
#define ADMIN_STATUS_INVALID_PACKET         0x04
#define ADMIN_STATUS_FILE_TOO_LARGE         0x05
#define ADMIN_STATUS_INVALID_DIRECTORY      0x06
#define ADMIN_STATUS_BUSY                   0xFE

/*
 * File operation limits
 *
 * ADMIN_MAX_FILE_CONTENT: Maximum file content size in bytes.
 * This is set to 4000 bytes (arbitrary, derived from 4096 buffer minus packet overhead).
 *
 * Capacity estimate for .wpi schedule files:
 *   - Header (BEGIN + END lines): ~50 bytes
 *   - Remaining for ON/OFF lines: ~3950 bytes
 *   - Average ON/OFF line length: ~10 bytes (e.g., "ON H2M30\n")
 *   - Maximum schedule lines: ~395 ON/OFF lines (~200 ON/OFF cycles)
 *
 * Note: The .wpi parser (script.c) independently limits to 128 lines (WPI_MAX_LINES),
 * so in practice ~128 schedule lines is the effective limit regardless of buffer size.
 */
#define ADMIN_MAX_FILE_CONTENT              4000
#define ADMIN_MAX_FILENAME_LEN              48
#define ADMIN_MAX_FILEPATH_LEN              64

/**
 * Handle FILE_UPLOAD command
 * @param dir Directory index from I2C_ADMIN_DIR register
 * @return Status code for I2C_ADMIN_CONTEXT
 */
uint8_t file_admin_upload(uint8_t dir);

/**
 * Handle FILE_DOWNLOAD command
 * @param dir Directory index from I2C_ADMIN_DIR register
 * @return Status code for I2C_ADMIN_CONTEXT
 */
uint8_t file_admin_download(uint8_t dir);

/**
 * Handle FILE_DELETE command
 * @param dir Directory index from I2C_ADMIN_DIR register
 * @return Status code for I2C_ADMIN_CONTEXT
 */
uint8_t file_admin_delete(uint8_t dir);

/**
 * Load next chunk for chunked file download
 * Called by FILE_DOWNLOAD_NEXT command
 * @return Status code for I2C_ADMIN_CONTEXT
 */
uint8_t file_admin_load_chunk(void);

/**
 * Clear download session state
 * Called when directory changes or on new download request
 */
void file_admin_clear_download_state(void);

/**
 * Check whether a chunked file download session is active.
 *
 * @return true while a file download session is in progress
 */
bool file_admin_download_is_active(void);

/**
 * Check whether the current or most recently staged download session is a
 * quiet read-only inspection download (0xA661, 0xA762, 0xB065).
 * Kept intact across EOF until cleared so trailing 0xA964 resends stay quiet.
 *
 * @return true if routine debug logging should be suppressed for this download
 */
bool file_admin_download_is_quiet(void);

/**
 * Snapshot live RAM log ring buffer and stage the first download chunk.
 * Works regardless of I2C_ADMIN_DIR and does not touch FatFs.
 */
uint8_t file_admin_log_ram_snapshot(void);

/**
 * Start a chunked download of the tail of /log/WittyPi5.log.
 * Tail length is read from I2C_EXT_PARAM in KiB (0 defaults to 8 KiB).
 * Works regardless of I2C_ADMIN_DIR.
 */
uint8_t file_admin_log_tail(void);

/**
 * Truncate /log/WittyPi5.log, remove /log/WittyPi5.log.1, and clear any
 * active download session on /log/WittyPi5.log.
 */
uint8_t file_admin_log_truncate(void);

/**
 * Rewind download_buffer_index to 0 so the currently staged download chunk
 * (data or EOF) is re-delivered without advancing the file/RAM offset.
 */
uint8_t file_admin_download_resend(void);

/**
 * Stage an arbitrary in-memory buffer for chunked download (<LLLL|data|HH> + EOF).
 * Works regardless of I2C_ADMIN_DIR and does not touch FatFs.
 */
uint8_t file_admin_stage_memory_download(const uint8_t *data, size_t len);

#endif
