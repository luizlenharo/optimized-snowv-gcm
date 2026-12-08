#ifndef SNOWV_AVX2_H
#define SNOWV_AVX2_H

#include <immintrin.h>
#include <stdint.h>
#include <string.h>

#include "../../analysis/mca_markers.h"

typedef struct {
    __m256i hi, lo;
    __m128i R1, R2, R3;
} snowv256;

static inline __m128i snowv_keystream(snowv256 *s)
{
    const __m256i mul = _mm256_blend_epi32(_mm256_set1_epi16(0x990f),
                                           _mm256_set1_epi16((short)0xc963), 0xf0);
    const __m256i inv = _mm256_blend_epi32(_mm256_set1_epi16(0x3379),
                                           _mm256_set1_epi16(0x1b4f), 0xf0);
    const __m128i sigma = _mm_set_epi8(15, 11, 7, 3, 14, 10, 6, 2,
                                       13, 9, 5, 1, 12, 8, 4, 0);
    const __m128i zero = _mm_setzero_si128();

    __m128i T1 = _mm256_extracti128_si256(s->hi, 1);
    __m128i T2 = _mm256_castsi256_si128(s->lo);

    __m256i mulx = _mm256_xor_si256(_mm256_slli_epi16(s->lo, 1),
                                    _mm256_and_si256(mul, _mm256_srai_epi16(s->lo, 15)));
    __m256i invx = _mm256_xor_si256(_mm256_srli_epi16(s->hi, 1),
                                    _mm256_sign_epi16(inv, _mm256_slli_epi16(s->hi, 15)));
    __m256i hi_old = s->hi;
    s->hi = _mm256_xor_si256(
        _mm256_xor_si256(
            _mm256_blend_epi32(_mm256_alignr_epi8(s->hi, s->lo, 1 * 2),
                               _mm256_alignr_epi8(s->hi, s->lo, 3 * 2), 0xf0),
            _mm256_permute4x64_epi64(s->lo, 0x4e)),
        _mm256_xor_si256(invx, mulx));
    s->lo = hi_old;

    __m128i z = _mm_xor_si128(s->R2, _mm_add_epi32(s->R1, T1));

    __m128i R3new = _mm_aesenc_si128(s->R2, zero);
    __m128i R2new = _mm_aesenc_si128(s->R1, zero);
    s->R1 = _mm_shuffle_epi8(_mm_add_epi32(s->R2, _mm_xor_si128(s->R3, T2)), sigma);
    s->R3 = R3new;
    s->R2 = R2new;
    return z;
}

static inline void snowv_setup(snowv256 *s, const uint8_t key[32], const uint8_t iv[16],
                               int aead)
{
    s->R1 = s->R2 = s->R3 = _mm_setzero_si128();
    s->hi = _mm256_loadu_si256((const __m256i *)key);
    s->lo = _mm256_zextsi128_si256(_mm_loadu_si128((const __m128i *)iv));
    if (aead)
        s->lo = _mm256_inserti128_si256(s->lo,
                                        _mm_loadu_si128((const __m128i *)"AlexEkd JingThom"), 1);

    for (int i = 0; i < 15; i++) {
        __m128i z = snowv_keystream(s);
        s->hi = _mm256_xor_si256(s->hi, _mm256_zextsi128_si256(z));
    }

    s->R1 = _mm_xor_si128(s->R1, _mm_loadu_si128((const __m128i *)(key + 0)));
    __m128i z = snowv_keystream(s);
    s->hi = _mm256_xor_si256(s->hi, _mm256_zextsi128_si256(z));
    s->R1 = _mm_xor_si128(s->R1, _mm_loadu_si128((const __m128i *)(key + 16)));
}

static inline void snowv_xor(snowv256 *s, const uint8_t *in, uint8_t *out, size_t len)
{
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        MCA_BEGIN("snowv_xor");
        _mm_storeu_si128((__m128i *)(out + i),
                         _mm_xor_si128(_mm_loadu_si128((const __m128i *)(in + i)),
                                       snowv_keystream(s)));
        MCA_END("snowv_xor");
    }
    if (i < len) {
        uint8_t buf[16] = { 0 };
        memcpy(buf, in + i, len - i);
        _mm_storeu_si128((__m128i *)buf,
                         _mm_xor_si128(_mm_loadu_si128((const __m128i *)buf),
                                       snowv_keystream(s)));
        memcpy(out + i, buf, len - i);
    }
}

static inline void snowv_fill(snowv256 *s, uint8_t *out, size_t len)
{
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        MCA_BEGIN("snowv_fill");
        _mm_storeu_si128((__m128i *)(out + i), snowv_keystream(s));
        MCA_END("snowv_fill");
    }
    if (i < len) {
        uint8_t buf[16];
        _mm_storeu_si128((__m128i *)buf, snowv_keystream(s));
        memcpy(out + i, buf, len - i);
    }
}

static inline __m128i bswap128(__m128i x)
{
    return _mm_shuffle_epi8(x, _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7,
                                            8, 9, 10, 11, 12, 13, 14, 15));
}

#endif
