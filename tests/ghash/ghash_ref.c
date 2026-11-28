/*
 * GHASH de referência, bit a bit, do NIST SP 800-38D. Otimizado para ser
 * óbvio, não rápido: cada passo corresponde a uma linha do Algoritmo 1.
 *
 * Bloco = string de 128 bits; bit 0 é o MSB do byte 0, bit 127 é o LSB do
 * byte 15. R = 11100001 || 0^120.
 *
 * É exatamente o GHASH do SNOW-V-GCM (artigo, seção 4 e Apêndice D):
 * H = z(0), tag = GHASH_H(A, C) XOR z(1). Ver ghash_ref.h.
 */
#include "ghash_ref.h"

#include <string.h>

/* bit i do bloco, i = 0 é o mais à esquerda (MSB do byte 0) */
static int bit(const uint8_t b[16], int i)
{
    return (b[i / 8] >> (7 - i % 8)) & 1;
}

/* V >> 1 como string de 128 bits: todo bit anda uma posição para a direita */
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

/* Algoritmo 1: Z = X · Y */
void gf128_mul_ref(const uint8_t x[16], const uint8_t y[16], uint8_t z[16])
{
    static const uint8_t R[16] = { 0xe1 };   /* 11100001 || 0^120 */
    uint8_t Z[16] = { 0 }, V[16];
    memcpy(V, y, 16);

    for (int i = 0; i < 128; i++) {
        if (bit(x, i))               /* x_i = 1: Z ^= V */
            xor_block(Z, V);
        int lsb = bit(V, 127);
        shift_right(V);              /* V = V >> 1 */
        if (lsb)                     /* ... XOR R se LSB(V) era 1 */
            xor_block(V, R);
    }
    memcpy(z, Z, 16);
}

/* Y = (Y ^ X) · H */
static void absorb(uint8_t Y[16], const uint8_t X[16], const uint8_t H[16])
{
    xor_block(Y, X);
    gf128_mul_ref(Y, H, Y);
}

/* Absorve buf em blocos de 16; o último bloco parcial é completado com zeros. */
static void absorb_padded(uint8_t Y[16], const uint8_t *buf, size_t len, const uint8_t H[16])
{
    for (size_t off = 0; off < len; off += 16) {
        uint8_t X[16] = { 0 };
        memcpy(X, buf + off, len - off < 16 ? len - off : 16);
        absorb(Y, X, H);
    }
}

/* [v]_64 big-endian */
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
    put_be64(L, (uint64_t)aadlen * 8);       /* comprimentos em bits */
    put_be64(L + 8, (uint64_t)ctlen * 8);
    absorb(Y, L, h);
    memcpy(out, Y, 16);
}
