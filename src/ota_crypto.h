#ifndef _OTA_CRYPTO_H_
#define _OTA_CRYPTO_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define OTA_SHA256_DIGEST_SIZE 32u
#define OTA_SHA256_BLOCK_SIZE  64u

typedef struct {
    uint32_t state[8];
    uint64_t bitcount;
    uint8_t buffer[OTA_SHA256_BLOCK_SIZE];
    size_t buffer_len;
} ota_sha256_ctx_t;

void ota_sha256_init(ota_sha256_ctx_t *ctx);
void ota_sha256_update(ota_sha256_ctx_t *ctx, const uint8_t *data, size_t len);
void ota_sha256_final(ota_sha256_ctx_t *ctx, uint8_t digest[OTA_SHA256_DIGEST_SIZE]);
bool ota_sha256_equal(const uint8_t a[OTA_SHA256_DIGEST_SIZE],
                      const uint8_t b[OTA_SHA256_DIGEST_SIZE]);

uint32_t ota_crc32_update(uint32_t crc, const uint8_t *data, size_t len);
uint32_t ota_crc32(const uint8_t *data, size_t len);

#endif
