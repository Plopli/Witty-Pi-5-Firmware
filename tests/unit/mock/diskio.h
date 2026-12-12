#ifndef MOCK_DISKIO_H
#define MOCK_DISKIO_H

#include "ff.h"

typedef BYTE DSTATUS;
typedef uint32_t LBA_t;

typedef enum {
    RES_OK = 0,
    RES_ERROR,
    RES_WRPRT,
    RES_NOTRDY,
    RES_PARERR
} DRESULT;

#define GET_SECTOR_SIZE 2

#endif
