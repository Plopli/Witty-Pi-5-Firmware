#include <stdio.h>
#include <pico/stdlib.h>
#include <hardware/sync.h>
#include <hardware/powman.h>

#include <ff.h>

#include <string.h>
#include <stdarg.h>

#include "log.h"
#include "conf.h"
#include "main.h"
#include "rtc.h"
#include "i2c.h"
#include "file_admin.h"
#include "usb_msc_device.h"
#include "ota.h"

#define MAX_MESSAGE_SIZE    256
#define BUFFER_SIZE         LOG_BUFFER_SIZE
#define BUFFER_MASK         (LOG_BUFFER_SIZE - 1u)

#define TIME_HEADER_SIZE    21  // [MM-DD HH:mm:ss.SSS]

#define SUPPRESS_LOG_FILE_SAVING_US     5000000

#define LOG_SAVE_I2C_QUIET_MS           10

#define LOG_DOWNLOAD_STREAM_IDLE_MS     500

typedef struct {
    volatile uint32_t write_idx;
    volatile uint32_t read_idx;
    volatile uint32_t file_idx;
    char buffer[BUFFER_SIZE];
} log_buffer_t;

static log_buffer_t log_buffer = {0};

extern FATFS filesystem;

/**
 * Check whether the log should be saved to file
 *
 * @return true for saving to file, false otherwise
 */
bool is_log_saving_to_file(void) {
    return conf_get(CONF_LOG_TO_FILE) != 0;
}

/**
 * Set whether the log should be saved to file
 *
 * @param s2f true for saving to file, false otherwise
 */
void log_save_to_file(bool s2f) {
    conf_set(CONF_LOG_TO_FILE, s2f ? 1 : 0);
}

static bool is_log_file_save_urgent(void) {
    uint32_t pending_file_bytes = log_buffer.write_idx - log_buffer.file_idx;

    return pending_file_bytes > BUFFER_SIZE - MAX_MESSAGE_SIZE;
}

static size_t ms_timestamp_to_str(int64_t ms_timestamp, char *buf, size_t buf_size) {
    if (buf == NULL || buf_size == 0) {
        return 0;
    }
    if (ms_timestamp < 0) {
        ms_timestamp = 0;
    }
    int32_t millisec = (int32_t)(ms_timestamp % 1000);
    int64_t sec_since_2000 = (ms_timestamp / 1000) - TIMESTAMP_2000_01_01;
    if (sec_since_2000 < 0) {
        sec_since_2000 = 0;
    }
    DateTime dt = {0};
    timestamp_to_datetime(sec_since_2000, &dt);
    int n = snprintf(buf, buf_size, "[%02d-%02d %02d:%02d:%02d.%03d] ",
                     dt.month, dt.day, dt.hour, dt.min, dt.sec, millisec);
    if (n < 0) {
        return 0;
    }
    if ((size_t)n >= buf_size) {
        return buf_size - 1;
    }
    return (size_t)n;
}

bool log_write(const char* data, size_t len) {
    if (data == NULL) {
        return false;
    }
    if (len == 0) {
        return true;
    }

    uint32_t ints = save_and_disable_interrupts();
    uint32_t write_idx = log_buffer.write_idx;
    uint32_t read_idx = log_buffer.read_idx;
    uint32_t used = write_idx - read_idx;

    if (len > BUFFER_SIZE || used > BUFFER_SIZE || len > (size_t)(BUFFER_SIZE - used)) {
        restore_interrupts(ints);
        return false;   // Message is too long or buffer is full
    }

    for (size_t i = 0; i < len; i++) {
        log_buffer.buffer[(write_idx + i) & BUFFER_MASK] = data[i];
    }

    __dmb();

    log_buffer.write_idx = write_idx + (uint32_t)len;
    restore_interrupts(ints);

    return true;
}

/**
 * Submit a log message
 *
 * @param fmt The printf format of the message
 */
void debug_log(const char* format, ...) {
    char local_buffer[MAX_MESSAGE_SIZE + 1];

    int64_t timestamp = powman_timer_get_ms();
    size_t header_len = ms_timestamp_to_str(timestamp, local_buffer, sizeof(local_buffer));
    if (header_len >= sizeof(local_buffer) - 1) {
        return;
    }

    size_t msg_cap = sizeof(local_buffer) - header_len;
    va_list args;
    va_start(args, format);
    int len = vsnprintf(local_buffer + header_len, msg_cap, format, args);
    va_end(args);

    if (len > 0) {
        size_t msg_len = ((size_t)len >= msg_cap) ? (msg_cap - 1) : (size_t)len;
        log_write(local_buffer, header_len + msg_len);
    }
}

/**
 * Print logs to serial port, save logs to file if needed
 */
void process_log_task(void) {

    uint32_t read_idx = log_buffer.read_idx;
    uint32_t write_idx = log_buffer.write_idx;
    uint32_t available = write_idx - read_idx;
    if (available > BUFFER_SIZE) {
        read_idx = write_idx - BUFFER_SIZE;
        available = BUFFER_SIZE;
    }

    // Print message in up to two contiguous chunks without modifying the ring buffer
    if (available > 0) {
        uint32_t start = read_idx & BUFFER_MASK;
        uint32_t first_chunk = BUFFER_SIZE - start;
        if (first_chunk > available) {
            first_chunk = available;
        }
        printf("%.*s", (int)first_chunk, &log_buffer.buffer[start]);
        uint32_t second_chunk = available - first_chunk;
        if (second_chunk > 0) {
            printf("%.*s", (int)second_chunk, &log_buffer.buffer[0]);
        }
        read_idx = write_idx;
    }

    stdio_flush();

    // save to file
    if (!is_log_saving_to_file()) {
        /*
         * Logs generated while file logging is disabled are serial-only.
         * Do not keep them as a backlog for a future re-enable.
         */
        log_buffer.file_idx = write_idx;
    } else {
        bool emergency_save = is_log_file_save_urgent();
        bool i2c_quiet = i2c_external_slave_is_quiet(LOG_SAVE_I2C_QUIET_MS);
        bool download_stream_pending = i2c_download_stream_has_pending_data();
        bool download_session_active = file_admin_download_is_active();
        bool download_stream_protected =
            download_session_active || download_stream_pending;
        bool download_stream_save_allowed =
            !download_stream_protected ||
            i2c_external_slave_is_quiet(LOG_DOWNLOAD_STREAM_IDLE_MS);
        bool emergency_save_allowed = download_stream_save_allowed;
        bool normal_save =
            download_stream_save_allowed &&
            !is_usb_msc_device_mounted() &&
            i2c_quiet;

        if (to_us_since_boot(get_absolute_time()) >= SUPPRESS_LOG_FILE_SAVING_US &&
                !i2c_is_upload_active() &&
                !ota_is_active() &&
                ((emergency_save && emergency_save_allowed) ||
                 normal_save)) {
            save_logs_to_file();
        }
    }

    __dmb();
    log_buffer.read_idx = read_idx;
}

/**
 * Save logs to file
 */
void save_logs_to_file(void) {

    uint32_t write_idx = log_buffer.write_idx;
    uint32_t start_idx = log_buffer.file_idx;
    uint32_t available = write_idx - start_idx;

    if (available == 0) {
        return;
    }

    if (available > BUFFER_SIZE) {
        printf(
            "Log file backlog overflow, discarding %u bytes.\n",
            available
        );
        log_buffer.file_idx = write_idx;
        return;
    }

    /*
     * Keep the external I2C slave unavailable for the entire filesystem
     * operation. flash_fatfs_write() may acquire nested pauses while
     * programming individual flash sectors.
     */
    bool i2c_pause_acquired = i2c_external_slave_pause();

    static FIL fp = {0};

    FILINFO log_info = {0};
    FRESULT stat_res = f_stat(LOG_FILE_PATH, &log_info);
    bool need_rotate = (stat_res == FR_OK &&
                        log_info.fsize > 0u &&
                        ((uint64_t)log_info.fsize + (uint64_t)available >
                         (uint64_t)LOG_FILE_MAX_BYTES));

    BYTE open_mode = FA_OPEN_APPEND | FA_WRITE;
    if (need_rotate) {
        (void)f_unlink(LOG_FILE_ROTATED_PATH);
        FRESULT rename_res = f_rename(LOG_FILE_PATH, LOG_FILE_ROTATED_PATH);
        if (rename_res != FR_OK) {
            printf("Rotate log file failed (%u)\n", rename_res);
            goto done;
        }
        open_mode = FA_CREATE_ALWAYS | FA_WRITE;
    }

    FRESULT res = f_open(&fp, LOG_FILE_PATH, open_mode);
    if (res != FR_OK) {
        printf("Open log file failed (%u)\n", res);
        goto done;
    }

    uint32_t written_count = 0;

    for (uint32_t i = 0; i < available; i++) {
        UINT bw = 0;

        res = f_write(
            &fp,
            &log_buffer.buffer[
                (start_idx + i) & BUFFER_MASK
            ],
            1,
            &bw
        );

        if (res != FR_OK || bw != 1) {
            printf(
                "Write log file failed (%u, %u bytes written)\n",
                res,
                bw
            );
            break;
        }

        written_count++;
    }

    bool synced = false;

    if (written_count > 0) {
        res = f_sync(&fp);
        if (res == FR_OK) {
            synced = true;
        } else {
            printf("Sync log file failed (%u)\n", res);
        }
    }

    FRESULT close_res = f_close(&fp);
    if (close_res != FR_OK) {
        printf("Close log file failed (%u)\n", close_res);
    } else if (!synced && written_count > 0) {
        /*
         * f_close() performs its own f_sync(). If it succeeds after an
         * earlier f_sync() failure, the written data has been committed.
         */
        synced = true;
    }

    if (synced) {
        log_buffer.file_idx = start_idx + written_count;
    }

done:
    if (i2c_pause_acquired) {
        i2c_external_slave_resume();
    }
}

/**
 * Save pending logs if the log buffer is close to full.
 *
 * This function may temporarily pause the external I2C slave and should
 * only be called from a point where such a pause is safe.
 */
void save_logs_to_file_if_urgent(void) {
    if (!is_log_saving_to_file() ||
        to_us_since_boot(get_absolute_time()) < SUPPRESS_LOG_FILE_SAVING_US ||
        !is_log_file_save_urgent()) {
        return;
    }

    save_logs_to_file();
}

size_t log_copy_ring_buffer(uint8_t *dst, size_t max_len) {
    if (dst == NULL || max_len == 0) {
        return 0;
    }

    uint32_t ints = save_and_disable_interrupts();
    uint32_t write_idx = log_buffer.write_idx;
    uint32_t avail = (write_idx >= LOG_BUFFER_SIZE) ? LOG_BUFFER_SIZE : write_idx;
    size_t to_copy = (avail > max_len) ? max_len : (size_t)avail;

    if (to_copy > 0) {
        uint32_t start = (write_idx - (uint32_t)to_copy) & BUFFER_MASK;
        size_t first_chunk = LOG_BUFFER_SIZE - start;
        if (first_chunk > to_copy) {
            first_chunk = to_copy;
        }
        memcpy(dst, &log_buffer.buffer[start], first_chunk);
        size_t second_chunk = to_copy - first_chunk;
        if (second_chunk > 0) {
            memcpy(dst + first_chunk, &log_buffer.buffer[0], second_chunk);
        }
    }
    restore_interrupts(ints);

    return to_copy;
}

bool log_truncate_files(void) {
    usb_msc_ensure_ejected();

    bool i2c_pause_acquired = i2c_external_slave_pause();
    bool ok = false;

    static FIL fp = {0};
    FRESULT open_res = f_open(&fp, LOG_FILE_PATH, FA_CREATE_ALWAYS | FA_WRITE);
    if (open_res == FR_OK) {
        FRESULT close_res = f_close(&fp);
        FRESULT unlink_res = f_unlink(LOG_FILE_ROTATED_PATH);
        if (close_res == FR_OK && (unlink_res == FR_OK || unlink_res == FR_NO_FILE)) {
            uint32_t ints = save_and_disable_interrupts();
            log_buffer.file_idx = log_buffer.write_idx;
            restore_interrupts(ints);
            ok = true;
        }
    }

    if (i2c_pause_acquired) {
        i2c_external_slave_resume();
    }

    return ok;
}