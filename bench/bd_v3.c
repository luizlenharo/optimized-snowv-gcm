/* Peças da v3 para o microbench (ver bench/breakdown.h). */
#define impl_v3 bd_unused_impl_v3
#include "../versions/v3/snowv_gcm_v3.c"
#undef impl_v3

#include "breakdown.h"

void bd_v3_setup(const uint8_t key[32], const uint8_t iv[16], uint8_t out[32])
{
    snowv256 s;
    snowv_setup(&s, key, iv, 1);
    _mm_storeu_si128((__m128i *)out, snowv_keystream(&s));
    _mm_storeu_si128((__m128i *)(out + 16), snowv_keystream(&s));
}

void bd_v3_powers(const uint8_t h[16], int n, uint8_t out[16])
{
    ghash_key256 K;
    ghash_key256_init(&K, _mm_loadu_si128((const __m128i *)h), n);
    __m128i x = K.k.h[0];
    for (int i = 1; i < n; i++)
        x = _mm_xor_si128(x, _mm_xor_si128(K.k.h[i], K.k.hk[i]));
    if (n == AGG)
        for (int j = 0; j < AGG / 2; j++)
            x = _mm_xor_si128(x, fold128(_mm256_xor_si256(K.hp[j], K.hpk[j])));
    _mm_storeu_si128((__m128i *)out, x);
}

void bd_gfmul(const uint8_t a[16], const uint8_t b[16], uint8_t out[16])
{
    __m128i bb = _mm_loadu_si128((const __m128i *)b);
    _mm_storeu_si128((__m128i *)out,
                     gfmul(_mm_loadu_si128((const __m128i *)a), bb, kara_term(bb)));
}
