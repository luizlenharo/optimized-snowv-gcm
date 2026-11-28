/*
 * ghash_clmul.h — GHASH agregado com PCLMULQDQ de 128 bits, compartilhado
 * pela v2 e pela v3 (que o usa no resto < 8 blocos). Tudo static inline.
 *
 *   - 8 blocos por vez pela forma agregada do Horner:
 *         Y' = (Y ^ X1)·H^8 ^ X2·H^7 ^ ... ^ X8·H
 *     os produtos de 256 bits são somados sem reduzir e a soma passa por
 *     UMA redução (a redução é linear, então reduzir a soma = somar as
 *     reduções);
 *   - cada produto 128×128 com Karatsuba: 3 PCLMULQDQ em vez de 4, com o
 *     termo (H.hi ^ H.lo) de cada potência pré-calculado;
 *   - o resto (< 8 blocos) vai num grupo menor, com H^k..H^1, também com
 *     uma redução só.
 *
 * Domínio e redução da v1 (Intel, Gueron e Kounavis, fig. 5): blocos com os
 * bytes invertidos, produto deslocado 1 bit à esquerda por causa da
 * reflexão, redução módulo x^128 + x^7 + x^2 + x + 1 por deslocamentos.
 * O cálculo das potências fica em cada versão (ordens diferentes).
 */
#ifndef GHASH_CLMUL_H
#define GHASH_CLMUL_H

#include <immintrin.h>
#include <stdint.h>
#include <string.h>

#include "snowv_avx2.h"   /* bswap128 */

#define AGG 8   /* blocos por redução */

typedef struct {
    __m128i h[AGG];    /* h[i] = H^(i+1), domínio refletido */
    __m128i hk[AGG];   /* metade baixa de hk[i] = h[i].hi ^ h[i].lo (Karatsuba) */
} ghash_key;

/* Soma de produtos de 256 bits ainda não reduzidos, em três partes (Karatsuba). */
typedef struct { __m128i lo, hi, mid; } acc256;

static inline acc256 acc256_zero(void)
{
    acc256 a = { _mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_si128() };
    return a;
}

/* acc += x · h (sem reduzir); hk = termo de Karatsuba de h. */
static inline void acc_mul(acc256 *a, __m128i x, __m128i h, __m128i hk)
{
    __m128i xk = _mm_xor_si128(x, _mm_shuffle_epi32(x, 0x4e));   /* x.hi ^ x.lo */
    a->lo  = _mm_xor_si128(a->lo,  _mm_clmulepi64_si128(x, h, 0x00));
    a->hi  = _mm_xor_si128(a->hi,  _mm_clmulepi64_si128(x, h, 0x11));
    a->mid = _mm_xor_si128(a->mid, _mm_clmulepi64_si128(xk, hk, 0x00));
}

/* Reduz o produto de 256 bits acumulado para 128 bits (mesma sequência da v1). */
static inline __m128i reduce(acc256 a)
{
    __m128i t2, t3, t4, t5, t6, t7, t8, t9;

    /* Karatsuba: termo do meio = mid ^ lo ^ hi; produto = t6:t3 */
    t4 = _mm_xor_si128(a.mid, _mm_xor_si128(a.lo, a.hi));
    t3 = _mm_xor_si128(a.lo, _mm_slli_si128(t4, 8));
    t6 = _mm_xor_si128(a.hi, _mm_srli_si128(t4, 8));

    /* t6:t3 <<= 1 (compensa a reflexão dos bits) */
    t7 = _mm_srli_epi32(t3, 31);
    t8 = _mm_srli_epi32(t6, 31);
    t3 = _mm_slli_epi32(t3, 1);
    t6 = _mm_slli_epi32(t6, 1);
    t9 = _mm_srli_si128(t7, 12);
    t8 = _mm_slli_si128(t8, 4);
    t7 = _mm_slli_si128(t7, 4);
    t3 = _mm_or_si128(t3, t7);
    t6 = _mm_or_si128(t6, t8);
    t6 = _mm_or_si128(t6, t9);

    /* redução módulo x^128 + x^7 + x^2 + x + 1 */
    t7 = _mm_slli_epi32(t3, 31);
    t8 = _mm_slli_epi32(t3, 30);
    t9 = _mm_slli_epi32(t3, 25);
    t7 = _mm_xor_si128(t7, t8);
    t7 = _mm_xor_si128(t7, t9);
    t8 = _mm_srli_si128(t7, 4);
    t7 = _mm_slli_si128(t7, 12);
    t3 = _mm_xor_si128(t3, t7);

    t2 = _mm_srli_epi32(t3, 1);
    t4 = _mm_srli_epi32(t3, 2);
    t5 = _mm_srli_epi32(t3, 7);
    t2 = _mm_xor_si128(t2, t4);
    t2 = _mm_xor_si128(t2, t5);
    t2 = _mm_xor_si128(t2, t8);
    t3 = _mm_xor_si128(t3, t2);
    return _mm_xor_si128(t6, t3);
}

static inline __m128i kara_term(__m128i h)
{
    return _mm_xor_si128(h, _mm_shuffle_epi32(h, 0x4e));
}

/* a · b reduzido; bk = termo de Karatsuba de b. */
static inline __m128i gfmul(__m128i a, __m128i b, __m128i bk)
{
    acc256 t = acc256_zero();
    acc_mul(&t, a, b, bk);
    return reduce(t);
}

/*
 * Absorve k blocos (1 ≤ k ≤ AGG, já no domínio refletido) com uma redução:
 *   Y' = (Y ^ x[0])·H^k ^ x[1]·H^(k-1) ^ ... ^ x[k-1]·H
 */
static inline __m128i ghash_blocks(const ghash_key *K, __m128i y, const __m128i *x, int k)
{
    acc256 a = acc256_zero();
    acc_mul(&a, _mm_xor_si128(y, x[0]), K->h[k - 1], K->hk[k - 1]);
    for (int j = 1; j < k; j++)
        acc_mul(&a, x[j], K->h[k - 1 - j], K->hk[k - 1 - j]);
    return reduce(a);
}

/* Absorve len < 16·AGG bytes num grupo só; o último bloco, se parcial, com zeros. */
static inline __m128i ghash_tail(const ghash_key *K, __m128i y,
                                 const uint8_t *data, size_t len)
{
    __m128i x[AGG];
    size_t i = 0;
    int k = 0;

    if (!len)
        return y;
    for (; i + 16 <= len; i += 16)
        x[k++] = bswap128(_mm_loadu_si128((const __m128i *)(data + i)));
    if (i < len) {
        uint8_t buf[16] = { 0 };
        memcpy(buf, data + i, len - i);
        x[k++] = bswap128(_mm_loadu_si128((const __m128i *)buf));
    }
    return ghash_blocks(K, y, x, k);
}

/* Absorve data (AAD ou texto cifrado) em grupos de AGG blocos + resto. */
static inline __m128i ghash_update(const ghash_key *K, __m128i y,
                                   const uint8_t *data, size_t len)
{
    __m128i x[AGG];
    size_t i = 0;

    for (; i + 16 * AGG <= len; i += 16 * AGG) {
        MCA_BEGIN("ghash_agg8");
        for (int j = 0; j < AGG; j++)
            x[j] = bswap128(_mm_loadu_si128((const __m128i *)(data + i + 16 * j)));
        y = ghash_blocks(K, y, x, AGG);
        MCA_END("ghash_agg8");
    }
    return ghash_tail(K, y, data + i, len - i);
}

/* Bloco final [len(A)]_64 || [len(C)]_64 em bits; com os bytes invertidos,
 * len(C) é a metade baixa. */
static inline __m128i ghash_lenblock(size_t aadlen, size_t ctlen)
{
    return _mm_set_epi64x((long long)((uint64_t)aadlen * 8),
                          (long long)((uint64_t)ctlen * 8));
}

/* Potências necessárias para um pacote: min(AGG, max(blocos de A, blocos de C, 1)). */
static inline int ghash_npowers(size_t aadlen, size_t ctlen)
{
    size_t a = (aadlen + 15) / 16, c = (ctlen + 15) / 16;
    size_t n = a > c ? a : c;
    return n < 1 ? 1 : n > AGG ? AGG : (int)n;
}

#endif
