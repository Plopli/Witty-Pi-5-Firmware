#include "ota_crypto.h"

#include <string.h>

static inline uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

static inline uint32_t load_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |
           ((uint32_t)p[3]);
}

static inline void store_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static const uint32_t sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static void sha256_transform(uint32_t state[8], const uint8_t block[OTA_SHA256_BLOCK_SIZE]) {
    uint32_t w[64];
    for (size_t i = 0; i < 16u; i++) {
        w[i] = load_be32(block + i * 4u);
    }
    for (size_t i = 16u; i < 64u; i++) {
        uint32_t s0 = rotr32(w[i - 15u], 7u) ^ rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
        uint32_t s1 = rotr32(w[i - 2u], 17u) ^ rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }

    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];
    uint32_t f = state[5];
    uint32_t g = state[6];
    uint32_t h = state[7];

    for (size_t i = 0; i < 64u; i++) {
        uint32_t s1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + s1 + ch + sha256_k[i] + w[i];
        uint32_t s0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void ota_sha256_init(ota_sha256_ctx_t *ctx) {
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
    ctx->bitcount = 0u;
    ctx->buffer_len = 0u;
}

void ota_sha256_update(ota_sha256_ctx_t *ctx, const uint8_t *data, size_t len) {
    if (len == 0u || data == NULL) {
        return;
    }
    ctx->bitcount += (uint64_t)len * 8u;

    size_t offset = 0u;
    if (ctx->buffer_len > 0u) {
        size_t need = OTA_SHA256_BLOCK_SIZE - ctx->buffer_len;
        size_t copy_len = (len < need) ? len : need;
        memcpy(ctx->buffer + ctx->buffer_len, data, copy_len);
        ctx->buffer_len += copy_len;
        offset += copy_len;
        if (ctx->buffer_len == OTA_SHA256_BLOCK_SIZE) {
            sha256_transform(ctx->state, ctx->buffer);
            ctx->buffer_len = 0u;
        }
    }

    while (len - offset >= OTA_SHA256_BLOCK_SIZE) {
        sha256_transform(ctx->state, data + offset);
        offset += OTA_SHA256_BLOCK_SIZE;
    }

    if (offset < len) {
        size_t rem = len - offset;
        memcpy(ctx->buffer, data + offset, rem);
        ctx->buffer_len = rem;
    }
}

void ota_sha256_final(ota_sha256_ctx_t *ctx, uint8_t digest[OTA_SHA256_DIGEST_SIZE]) {
    uint64_t total_bits = ctx->bitcount;

    ctx->buffer[ctx->buffer_len++] = 0x80u;
    if (ctx->buffer_len > 56u) {
        memset(ctx->buffer + ctx->buffer_len, 0, OTA_SHA256_BLOCK_SIZE - ctx->buffer_len);
        sha256_transform(ctx->state, ctx->buffer);
        ctx->buffer_len = 0u;
    }
    memset(ctx->buffer + ctx->buffer_len, 0, 56u - ctx->buffer_len);
    store_be32(ctx->buffer + 56u, (uint32_t)(total_bits >> 32));
    store_be32(ctx->buffer + 60u, (uint32_t)(total_bits));
    sha256_transform(ctx->state, ctx->buffer);

    for (size_t i = 0; i < 8u; i++) {
        store_be32(digest + i * 4u, ctx->state[i]);
    }
}

bool ota_sha256_equal(const uint8_t a[OTA_SHA256_DIGEST_SIZE],
                      const uint8_t b[OTA_SHA256_DIGEST_SIZE]) {
    uint8_t diff = 0u;
    for (size_t i = 0; i < OTA_SHA256_DIGEST_SIZE; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0u;
}

/* IEEE 802.3 CRC-32 (reflected polynomial 0xEDB88320), 4-bit nibble table. */
static const uint32_t crc32_nibble[16] = {
    0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
    0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
    0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
    0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
};

uint32_t ota_crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
    if (data == NULL) {
        return crc;
    }
    for (size_t i = 0; i < len; i++) {
        uint8_t b = data[i];
        crc = (crc >> 4) ^ crc32_nibble[(crc ^ b) & 0x0Fu];
        crc = (crc >> 4) ^ crc32_nibble[(crc ^ (b >> 4)) & 0x0Fu];
    }
    return crc;
}

uint32_t ota_crc32(const uint8_t *data, size_t len) {
    return ~ota_crc32_update(0xFFFFFFFFu, data, len);
}
