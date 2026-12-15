/* Host MD5 (RFC 1321) behind the mbedTLS API used by the OTA module. */
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

struct mbedtls_md5_context {
    uint32_t state[4];
    uint64_t length;
    unsigned char buffer[64];
};

namespace test_md5 {
inline uint32_t rotl(uint32_t value, unsigned bits) { return (value << bits) | (value >> (32U - bits)); }
inline void block(uint32_t state[4], const unsigned char data[64]) {
    static const uint32_t k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const unsigned shifts[64] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
        6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t m[16];
    for (unsigned i = 0; i < 16U; i++) {
        m[i] = uint32_t(data[i * 4U]) | (uint32_t(data[i * 4U + 1U]) << 8U) |
               (uint32_t(data[i * 4U + 2U]) << 16U) | (uint32_t(data[i * 4U + 3U]) << 24U);
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    for (unsigned i = 0; i < 64U; i++) {
        uint32_t f;
        unsigned g;
        if (i < 16U) { f = (b & c) | (~b & d); g = i; }
        else if (i < 32U) { f = (d & b) | (~d & c); g = (5U * i + 1U) % 16U; }
        else if (i < 48U) { f = b ^ c ^ d; g = (3U * i + 5U) % 16U; }
        else { f = c ^ (b | ~d); g = (7U * i) % 16U; }
        const uint32_t next = d;
        d = c;
        c = b;
        b = b + rotl(a + f + k[i] + m[g], shifts[i]);
        a = next;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
}
} // namespace test_md5

inline void mbedtls_md5_init(mbedtls_md5_context *ctx) { std::memset(ctx, 0, sizeof(*ctx)); }
inline void mbedtls_md5_free(mbedtls_md5_context *ctx) { std::memset(ctx, 0, sizeof(*ctx)); }
inline int mbedtls_md5_starts(mbedtls_md5_context *ctx) {
    ctx->state[0] = 0x67452301U; ctx->state[1] = 0xefcdab89U;
    ctx->state[2] = 0x98badcfeU; ctx->state[3] = 0x10325476U;
    ctx->length = 0U;
    return 0;
}
inline int mbedtls_md5_update(mbedtls_md5_context *ctx, const unsigned char *data, size_t size) {
    for (size_t i = 0; i < size; i++) {
        ctx->buffer[ctx->length % 64U] = data[i];
        ctx->length++;
        if (ctx->length % 64U == 0U) { test_md5::block(ctx->state, ctx->buffer); }
    }
    return 0;
}
inline int mbedtls_md5_finish(mbedtls_md5_context *ctx, unsigned char out[16]) {
    const uint64_t bits = ctx->length * 8U;
    const unsigned char pad = 0x80U, zero = 0U;
    mbedtls_md5_update(ctx, &pad, 1U);
    while (ctx->length % 64U != 56U) { mbedtls_md5_update(ctx, &zero, 1U); }
    unsigned char tail[8];
    for (unsigned i = 0; i < 8U; i++) { tail[i] = static_cast<unsigned char>(bits >> (8U * i)); }
    mbedtls_md5_update(ctx, tail, sizeof(tail));
    for (unsigned i = 0; i < 16U; i++) { out[i] = static_cast<unsigned char>(ctx->state[i / 4U] >> (8U * (i % 4U))); }
    return 0;
}
/* Test helper: one-shot digest. */
inline void test_md5_digest(const unsigned char *data, size_t size, unsigned char out[16]) {
    mbedtls_md5_context ctx;
    mbedtls_md5_init(&ctx);
    mbedtls_md5_starts(&ctx);
    mbedtls_md5_update(&ctx, data, size);
    mbedtls_md5_finish(&ctx, out);
    mbedtls_md5_free(&ctx);
}
