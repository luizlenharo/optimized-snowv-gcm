#include <immintrin.h>
#include <stddef.h>
#include <stdint.h>

#include "mca_markers.h"

void demo_kernel(uint8_t *out, const uint8_t *in, size_t nblocks,
                 __m256i *state, __m256i h, __m256i hk, __m256i acc[3])
{
    __m256i r1 = state[0], r2 = state[1];
    __m256i lo = acc[0], hi = acc[1], mid = acc[2];

    for (size_t i = 0; i < nblocks; i++) {
        MCA_BEGIN("demo");
        __m256i x = _mm256_loadu_si256((const __m256i *)(in + 32 * i));

        __m256i t = _mm256_aesenc_epi128(r1, r2);
        r2 = _mm256_aesenc_epi128(r2, x);
        r1 = t;
        __m256i c = _mm256_xor_si256(x, _mm256_xor_si256(r1, r2));
        _mm256_storeu_si256((__m256i *)(out + 32 * i), c);

        __m256i cs = _mm256_xor_si256(c, _mm256_shuffle_epi32(c, 0x4e));
        lo  = _mm256_xor_si256(lo,  _mm256_clmulepi64_epi128(c, h, 0x00));
        hi  = _mm256_xor_si256(hi,  _mm256_clmulepi64_epi128(c, h, 0x11));
        mid = _mm256_xor_si256(mid, _mm256_clmulepi64_epi128(cs, hk, 0x00));
        MCA_END("demo");
    }

    state[0] = r1;
    state[1] = r2;
    acc[0] = lo;
    acc[1] = hi;
    acc[2] = mid;
}
