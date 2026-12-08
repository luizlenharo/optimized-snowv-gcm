#include "ghash_ref.h"

#include <string.h>

static int bit(const uint8_t b[16], int i)
{
    return (b[i / 8] >> (7 - i % 8)) & 1;
}

static void shift_right(uint8_t v[16])
{
    for (int j = 15; j > 0; j--)
        v[j] = (uint8_t)((v[j] >> 1) | (v[j - 1] << 7));
    v[0] >>= 1;
}

static void xor_block(uint8_t a[16], const uint8_t b[16])
{
    for (int j = 0; j < 16; j++)
        a[j] ^= b[j];
}

void gf128_mul_ref(const uint8_t x[16], const uint8_t y[16], uint8_t z[16])
{
    static const uint8_t R[16] = { 0xe1 };
    uint8_t Z[16] = { 0 }, V[16];
    memcpy(V, y, 16);

    for (int i = 0; i < 128; i++) {
        if (bit(x, i))
            xor_block(Z, V);
        int lsb = bit(V, 127);
        shift_right(V);
        if (lsb)
            xor_block(V, R);
    }
    memcpy(z, Z, 16);
}

static void absorb(uint8_t Y[16], const uint8_t X[16], const uint8_t H[16])
{
    xor_block(Y, X);
    gf128_mul_ref(Y, H, Y);
}

static void absorb_padded(uint8_t Y[16], const uint8_t *buf, size_t len, const uint8_t H[16])
{
    for (size_t off = 0; off < len; off += 16) {
        uint8_t X[16] = { 0 };
        memcpy(X, buf + off, len - off < 16 ? len - off : 16);
        absorb(Y, X, H);
    }
}

static void put_be64(uint8_t *p, uint64_t v)
{
    for (int j = 7; j >= 0; j--, v >>= 8)
        p[j] = (uint8_t)v;
}

void ghash_ref(const uint8_t h[16], const uint8_t *aad, size_t aadlen,
               const uint8_t *ct, size_t ctlen, uint8_t out[16])
{
    uint8_t Y[16] = { 0 }, L[16];

    absorb_padded(Y, aad, aadlen, h);
    absorb_padded(Y, ct, ctlen, h);
    put_be64(L, (uint64_t)aadlen * 8);
    put_be64(L + 8, (uint64_t)ctlen * 8);
    absorb(Y, L, h);
    memcpy(out, Y, 16);
}
