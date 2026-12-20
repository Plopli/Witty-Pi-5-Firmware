#ifndef MOCK_FF_H
#define MOCK_FF_H

#include <stdint.h>

typedef unsigned int UINT;
typedef unsigned char BYTE;
typedef unsigned short WORD;
typedef WORD WCHAR;
typedef unsigned long DWORD;
typedef int FRESULT;

typedef struct {
    unsigned position;
    uint32_t obj_size;
} FIL;

typedef struct {
    unsigned index;
} DIR;

typedef struct {
    uint32_t fsize;
    uint16_t fdate;
    uint16_t ftime;
    BYTE fattrib;
    char fname[256];
} FILINFO;

typedef struct {
    int dummy;
} FATFS;

#define FR_OK       0
#define FR_INT_ERR  2
#define FR_NO_FILE  4
#define FR_NO_PATH  5

#define FA_READ          0x01
#define FA_WRITE         0x02
#define FA_CREATE_ALWAYS 0x08
#define FA_OPEN_APPEND   0x30

#define AM_DIR 0x10

#define f_size(fp) ((fp)->obj_size)

FRESULT f_open(FIL *file, const char *path, BYTE mode);
FRESULT f_close(FIL *file);
FRESULT f_read(FIL *file, void *dst, UINT len, UINT *read);
FRESULT f_write(FIL *file, const void *src, UINT len, UINT *written);
FRESULT f_sync(FIL *file);
FRESULT f_lseek(FIL *file, DWORD ofs);
FRESULT f_stat(const char *path, FILINFO *info);
FRESULT f_opendir(DIR *dp, const char *path);
FRESULT f_readdir(DIR *dp, FILINFO *fno);
FRESULT f_closedir(DIR *dp);
FRESULT f_mkdir(const char *path);
FRESULT f_unlink(const char *path);
FRESULT f_rename(const char *path_old, const char *path_new);
FRESULT f_mount(FATFS *fs, const char *path, BYTE opt);
FRESULT f_unmount(const char *path);

#endif
