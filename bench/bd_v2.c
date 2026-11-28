/* Peças da v2 para o microbench (ver bench/breakdown.h). */
#define impl_v2 bd_unused_impl_v2
#include "../versions/v2/snowv_gcm_v2.c"
#undef impl_v2

#include "breakdown.h"

void bd_v2_powers(const uint8_t h[16], int n, uint8_t out[16])
{
    ghash_key K;
    ghash_key_init(&K, _mm_loadu_si128((const __m128i *)h), n);
    __m128i x = K.h[0];
    for (int i = 1; i < n; i++)
        x = _mm_xor_si128(x, _mm_xor_si128(K.h[i], K.hk[i]));
    _mm_storeu_si128((__m128i *)out, x);
}
