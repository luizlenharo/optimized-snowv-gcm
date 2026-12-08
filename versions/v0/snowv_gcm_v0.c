#include <string.h>

#include "snowv_gcm.h"

static const uint8_t sbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

static const uint8_t sigma[16] = { 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15 };

#define MAKEU32(a, b) (((uint32_t)(a) << 16) | (uint32_t)(b))
#define MAKEU16(a, b) ((uint16_t)(((unsigned)(a) << 8) | (unsigned)(b)))
#define ROTL32(w, n)  (((w) << (n)) | ((w) >> (32 - (n))))

typedef struct {
    uint16_t A[16], B[16];
    uint32_t R1[4], R2[4], R3[4];
} snowv_state;

static void aes_enc_round(uint32_t result[4], const uint32_t state[4])
{
    uint8_t sb[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            sb[i * 4 + j] = sbox[(state[i] >> (j * 8)) & 0xff];

    for (int j = 0; j < 4; j++) {
        uint32_t w = ((uint32_t)sb[(j * 4 + 0) % 16] << 24) |
                     ((uint32_t)sb[(j * 4 + 5) % 16] << 0) |
                     ((uint32_t)sb[(j * 4 + 10) % 16] << 8) |
                     ((uint32_t)sb[(j * 4 + 15) % 16] << 16);
        uint32_t t = ROTL32(w, 16) ^ ((w << 1) & 0xfefefefeu) ^
                     (((w >> 7) & 0x01010101u) * 0x1b);
        result[j] = w ^ t ^ ROTL32(t, 8);
    }
}

static uint16_t mul_x(uint16_t v, uint16_t c)
{
    return (v & 0x8000) ? (uint16_t)((v << 1) ^ c) : (uint16_t)(v << 1);
}

static uint16_t mul_x_inv(uint16_t v, uint16_t d)
{
    return (v & 0x0001) ? (uint16_t)((v >> 1) ^ d) : (uint16_t)(v >> 1);
}

static void permute_sigma(uint32_t state[4])
{
    uint8_t tmp[16];
    for (int i = 0; i < 16; i++)
        tmp[i] = (uint8_t)(state[sigma[i] >> 2] >> ((sigma[i] & 3) << 3));

    for (int i = 0; i < 4; i++)
        state[i] = MAKEU32(MAKEU16(tmp[4 * i + 3], tmp[4 * i + 2]),
                           MAKEU16(tmp[4 * i + 1], tmp[4 * i]));
}

static void fsm_update(snowv_state *s)
{
    uint32_t r1_old[4];
    memcpy(r1_old, s->R1, sizeof r1_old);

    for (int i = 0; i < 4; i++) {
        uint32_t t2 = MAKEU32(s->A[2 * i + 1], s->A[2 * i]);
        s->R1[i] = (t2 ^ s->R3[i]) + s->R2[i];
    }
    permute_sigma(s->R1);
    aes_enc_round(s->R3, s->R2);
    aes_enc_round(s->R2, r1_old);
}

static void lfsr_update(snowv_state *s)
{
    for (int i = 0; i < 8; i++) {
        uint16_t u = mul_x(s->A[0], 0x990f) ^ s->A[1] ^ mul_x_inv(s->A[8], 0xcc87) ^ s->B[0];
        uint16_t v = mul_x(s->B[0], 0xc963) ^ s->B[3] ^ mul_x_inv(s->B[8], 0xe4b1) ^ s->A[0];

        for (int j = 0; j < 15; j++) {
            s->A[j] = s->A[j + 1];
            s->B[j] = s->B[j + 1];
        }
        s->A[15] = u;
        s->B[15] = v;
    }
}

static void keystream_block(snowv_state *s, uint8_t z[16])
{
    for (int i = 0; i < 4; i++) {
        uint32_t t1 = MAKEU32(s->B[2 * i + 9], s->B[2 * i + 8]);
        uint32_t v = (t1 + s->R1[i]) ^ s->R2[i];
        z[i * 4 + 0] = (uint8_t)(v >> 0);
        z[i * 4 + 1] = (uint8_t)(v >> 8);
        z[i * 4 + 2] = (uint8_t)(v >> 16);
        z[i * 4 + 3] = (uint8_t)(v >> 24);
    }
    fsm_update(s);
    lfsr_update(s);
}

static void keyiv_setup(snowv_state *s, const uint8_t key[32], const uint8_t iv[16],
                        int aead)
{
    static const uint16_t aead_b[8] = {
        0x6c41, 0x7865, 0x6b45, 0x2064, 0x694a, 0x676e, 0x6854, 0x6d6f,
    };

    for (int i = 0; i < 8; i++) {
        s->A[i] = MAKEU16(iv[2 * i + 1], iv[2 * i]);
        s->A[i + 8] = MAKEU16(key[2 * i + 1], key[2 * i]);
        s->B[i] = aead ? aead_b[i] : 0x0000;
        s->B[i + 8] = MAKEU16(key[2 * i + 17], key[2 * i + 16]);
    }
    for (int i = 0; i < 4; i++)
        s->R1[i] = s->R2[i] = s->R3[i] = 0;

    for (int i = 0; i < 16; i++) {
        uint8_t z[16];
        keystream_block(s, z);

        for (int j = 0; j < 8; j++)
            s->A[j + 8] ^= MAKEU16(z[2 * j + 1], z[2 * j]);

        if (i == 14)
            for (int j = 0; j < 4; j++)
                s->R1[j] ^= MAKEU32(MAKEU16(key[4 * j + 3], key[4 * j + 2]),
                                    MAKEU16(key[4 * j + 1], key[4 * j + 0]));
        if (i == 15)
            for (int j = 0; j < 4; j++)
                s->R1[j] ^= MAKEU32(MAKEU16(key[4 * j + 19], key[4 * j + 18]),
                                    MAKEU16(key[4 * j + 17], key[4 * j + 16]));
    }
}

typedef struct { uint64_t hi, lo; } gf128;

static gf128 load_be128(const uint8_t b[16])
{
    gf128 x = { 0, 0 };
    for (int i = 0; i < 8; i++) {
        x.hi = (x.hi << 8) | b[i];
        x.lo = (x.lo << 8) | b[i + 8];
    }
    return x;
}

static void store_be128(uint8_t b[16], gf128 x)
{
    for (int i = 7; i >= 0; i--, x.hi >>= 8, x.lo >>= 8) {
        b[i] = (uint8_t)x.hi;
        b[i + 8] = (uint8_t)x.lo;
    }
}

static gf128 gf128_mul(gf128 x, gf128 y)
{
    gf128 z = { 0, 0 }, v = y;
    for (int i = 0; i < 128; i++) {
        uint64_t xi = i < 64 ? x.hi >> (63 - i) : x.lo >> (127 - i);
        if (xi & 1) {
            z.hi ^= v.hi;
            z.lo ^= v.lo;
        }
        uint64_t lsb = v.lo & 1;
        v.lo = (v.lo >> 1) | (v.hi << 63);
        v.hi >>= 1;
        if (lsb)
            v.hi ^= 0xe100000000000000ull;
    }
    return z;
}

static void ghash_update(gf128 h, gf128 *y, const uint8_t *data, size_t len)
{
    for (size_t off = 0; off < len; off += 16) {
        uint8_t blk[16] = { 0 };
        memcpy(blk, data + off, len - off < 16 ? len - off : 16);
        gf128 x = load_be128(blk);
        y->hi ^= x.hi;
        y->lo ^= x.lo;
        *y = gf128_mul(*y, h);
    }
}

static void v0_ghash(const uint8_t h[16], const uint8_t *aad, size_t aadlen,
                     const uint8_t *ct, size_t ctlen, uint8_t out[16])
{
    gf128 H = load_be128(h), y = { 0, 0 };

    ghash_update(H, &y, aad, aadlen);
    ghash_update(H, &y, ct, ctlen);
    y.hi ^= (uint64_t)aadlen * 8;
    y.lo ^= (uint64_t)ctlen * 8;
    y = gf128_mul(y, H);
    store_be128(out, y);
}

static void compute_tag(const uint8_t h[16], const uint8_t mask[16],
                        const uint8_t *aad, size_t aadlen,
                        const uint8_t *ct, size_t len, uint8_t tag[16])
{
    v0_ghash(h, aad, aadlen, ct, len, tag);
    for (int i = 0; i < 16; i++)
        tag[i] ^= mask[i];
}

static void xor_keystream(snowv_state *s, const uint8_t *in, uint8_t *out, size_t len)
{
    for (size_t i = 0; i < len; i += 16) {
        uint8_t z[16];
        size_t n = len - i < 16 ? len - i : 16;
        keystream_block(s, z);
        for (size_t j = 0; j < n; j++)
            out[i + j] = in[i + j] ^ z[j];
    }
}

static int v0_encrypt(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                      const uint8_t *aad, size_t aadlen, const uint8_t *pt, size_t len,
                      uint8_t *ct, uint8_t tag[AEAD_TAG_BYTES])
{
    snowv_state s;
    uint8_t h[16], mask[16];

    keyiv_setup(&s, key, iv, 1);
    keystream_block(&s, h);
    keystream_block(&s, mask);
    xor_keystream(&s, pt, ct, len);
    compute_tag(h, mask, aad, aadlen, ct, len, tag);
    return 0;
}

static int v0_decrypt(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                      const uint8_t *aad, size_t aadlen, const uint8_t *ct, size_t len,
                      const uint8_t tag[AEAD_TAG_BYTES], uint8_t *pt)
{
    snowv_state s;
    uint8_t h[16], mask[16], want[16];
    unsigned diff = 0;

    keyiv_setup(&s, key, iv, 1);
    keystream_block(&s, h);
    keystream_block(&s, mask);
    compute_tag(h, mask, aad, aadlen, ct, len, want);

    for (int i = 0; i < 16; i++)
        diff |= want[i] ^ tag[i];
    if (diff) {
        if (len)
            memset(pt, 0, len);
        return -1;
    }

    xor_keystream(&s, ct, pt, len);
    return 0;
}

static void v0_keystream(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                         uint8_t *out, size_t len)
{
    snowv_state s;
    uint8_t z[16];

    keyiv_setup(&s, key, iv, 0);
    for (size_t i = 0; i < len; i += 16) {
        keystream_block(&s, z);
        memcpy(out + i, z, len - i < 16 ? len - i : 16);
    }
}

const aead_impl impl_v0 = {
    .name = "v0",
    .desc = "Portable C reference (Appendix D), correctness oracle",
    .kind = IMPL_SNOWV,
    .features = 0,
    .ivlen = 16,
    .encrypt = v0_encrypt,
    .decrypt = v0_decrypt,
    .keystream = v0_keystream,
    .ghash = v0_ghash,
};
