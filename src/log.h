#ifndef _LOG_H_
#define _LOG_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LOG_BUFFER_SIZE       8192u
#define LOG_FILE_MAX_BYTES    (256u * 1024u)
#define LOG_FILE_PATH         "/log/WittyPi5.log"
#define LOG_FILE_ROTATED_PATH "/log/WittyPi5.log.1"


/**
 * Check whether the log should be saved to file
 * 
 * @return true for saving to file, false otherwise
 */
bool is_log_saving_to_file(void);


/**
 * Set whether the log should be saved to file
 * 
 * @param s2f true for saving to file, false otherwise
 */
void log_save_to_file(bool s2f);


/**
 * Submit a log message
 * 
 * @param fmt The printf format of the message
 */
void debug_log(const char* fmt, ...);


/**
 * Print logs to serial port, save logs to file if needed
 */
void process_log_task(void);


/**
 * Save logs to file
 */
void save_logs_to_file(void);


/**
 * Save pending logs if the log buffer is close to full.
 *
 * This function may temporarily pause the external I2C slave and should
 * only be called from a point where such a pause is safe.
 */
void save_logs_to_file_if_urgent(void);


/**
 * Copy the newest bytes from the RAM log ring buffer in chronological order
 * without modifying read_idx or file_idx and without touching FatFs.
 *
 * @param dst Destination buffer
 * @param max_len Maximum bytes to copy
 * @return Number of bytes copied
 */
size_t log_copy_ring_buffer(uint8_t *dst, size_t max_len);


/**
 * Truncate /log/WittyPi5.log to 0 bytes, remove /log/WittyPi5.log.1 if present,
 * and advance file_idx to write_idx so previously buffered lines are not rewritten.
 *
 * @return true on success, false on FatFs error
 */
bool log_truncate_files(void);

#endif