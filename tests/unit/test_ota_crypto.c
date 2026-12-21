#include <stdint.h>
#include <string.h>

#include "unity.h"
#include "ota_crypto.h"

void setUp(void) {
}

void tearDown(void) {
}

static void sha256_one_shot(const uint8_t *data, size_t len, uint8_t out[OTA_SHA256_DIGEST_SIZE]) {
    ota_sha256_ctx_t ctx;
    ota_sha256_init(&ctx);
    ota_sha256_update(&ctx, data, len);
    ota_sha256_final(&ctx, out);
}

static void test_sha256_empty_vector(void) {
    static const uint8_t expected[OTA_SHA256_DIGEST_SIZE] = {
        0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14,
        0x9a, 0xfb, 0xf4, 0xc8, 0x99, 0x6f, 0xb9, 0x24,
        0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b, 0x93, 0x4c,
        0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55
    };
    uint8_t digest[OTA_SHA256_DIGEST_SIZE];
    sha256_one_shot(NULL, 0u, digest);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, digest, OTA_SHA256_DIGEST_SIZE);
    TEST_ASSERT_TRUE(ota_sha256_equal(expected, digest));
}

static void test_sha256_abc_vector(void) {
    static const uint8_t expected[OTA_SHA256_DIGEST_SIZE] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
        0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
    };
    uint8_t digest[OTA_SHA256_DIGEST_SIZE];
    sha256_one_shot((const uint8_t *)"abc", 3u, digest);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, digest, OTA_SHA256_DIGEST_SIZE);
}

static void test_sha256_56_byte_padding_boundary(void) {
    /* NIST FIPS 180-4 448-bit (56-byte) vector triggers extra padding block */
    static const char msg[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    static const uint8_t expected[OTA_SHA256_DIGEST_SIZE] = {
        0x24, 0x8d, 0x6a, 0x61, 0xd2, 0x06, 0x38, 0xb8,
        0xe5, 0xc0, 0x26, 0x93, 0x0c, 0x3e, 0x60, 0x39,
        0xa3, 0x3c, 0xe4, 0x59, 0x64, 0xff, 0x21, 0x67,
        0xf6, 0xec, 0xed, 0xd4, 0x19, 0xdb, 0x06, 0xc1
    };
    uint8_t digest[OTA_SHA256_DIGEST_SIZE];
    sha256_one_shot((const uint8_t *)msg, 56u, digest);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, digest, OTA_SHA256_DIGEST_SIZE);
}

static void test_sha256_multi_block_and_streaming_equivalence(void) {
    /* NIST 112-byte vector */
    static const char msg[] =
        "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
        "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
    static const uint8_t expected[OTA_SHA256_DIGEST_SIZE] = {
        0xcf, 0x5b, 0x16, 0xa7, 0x78, 0xaf, 0x83, 0x80,
        0x03, 0x6c, 0xe5, 0x9e, 0x7b, 0x04, 0x92, 0x37,
        0x0b, 0x24, 0x9b, 0x11, 0xe8, 0xf0, 0x7a, 0x51,
        0xaf, 0xac, 0x45, 0x03, 0x7a, 0xfe, 0xe9, 0xd1
    };
    const size_t msg_len = 112u;
    uint8_t digest[OTA_SHA256_DIGEST_SIZE];

    sha256_one_shot((const uint8_t *)msg, msg_len, digest);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, digest, OTA_SHA256_DIGEST_SIZE);

    /* Stream in chunk sizes 1, 7, 13, and 64 */
    const size_t chunks[] = {1u, 7u, 13u, 64u};
    for (size_t c = 0; c < sizeof(chunks) / sizeof(chunks[0]); c++) {
        ota_sha256_ctx_t ctx;
        ota_sha256_init(&ctx);
        for (size_t pos = 0; pos < msg_len; pos += chunks[c]) {
            size_t step = (msg_len - pos < chunks[c]) ? (msg_len - pos) : chunks[c];
            ota_sha256_update(&ctx, (const uint8_t *)msg + pos, step);
        }
        ota_sha256_final(&ctx, digest);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, digest, OTA_SHA256_DIGEST_SIZE);
    }
}

static void test_sha256_equal_detects_single_bit_diff(void) {
    uint8_t a[OTA_SHA256_DIGEST_SIZE];
    uint8_t b[OTA_SHA256_DIGEST_SIZE];
    memset(a, 0xA5, sizeof(a));
    memcpy(b, a, sizeof(b));
    TEST_ASSERT_TRUE(ota_sha256_equal(a, b));

    b[0] ^= 0x01u;
    TEST_ASSERT_FALSE(ota_sha256_equal(a, b));
    b[0] = a[0];
    b[OTA_SHA256_DIGEST_SIZE - 1u] ^= 0x80u;
    TEST_ASSERT_FALSE(ota_sha256_equal(a, b));
}

static void test_crc32_ieee_vectors_and_streaming(void) {
    TEST_ASSERT_EQUAL_HEX32(0x00000000u, ota_crc32(NULL, 0u));
    TEST_ASSERT_EQUAL_HEX32(0x00000000u, ota_crc32((const uint8_t *)"", 0u));

    const uint8_t check[] = "123456789";
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, ota_crc32(check, 9u));

    uint32_t crc = 0xFFFFFFFFu;
    crc = ota_crc32_update(crc, check, 4u);
    crc = ota_crc32_update(crc, check + 4u, 5u);
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, ~crc);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_sha256_empty_vector);
    RUN_TEST(test_sha256_abc_vector);
    RUN_TEST(test_sha256_56_byte_padding_boundary);
    RUN_TEST(test_sha256_multi_block_and_streaming_equivalence);
    RUN_TEST(test_sha256_equal_detects_single_bit_diff);
    RUN_TEST(test_crc32_ieee_vectors_and_streaming);
    return UNITY_END();
}
