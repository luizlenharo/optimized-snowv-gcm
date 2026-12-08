#include <immintrin.h>
#include <string.h>

#include "snowv_gcm.h"
#include "../common/ghash_clmul.h"
#include "../common/snowv_avx2.h"

typedef struct {
    ghash_key k;
    __m256i hp[AGG / 2];
    __m256i hpk[AGG / 2];
} ghash_key256;

typedef struct { __m256i lo, hi, mid; } acc512;

static inline acc512 acc512_zero(void)
{
    acc512 a = { _mm256_setzero_si256(), _mm256_setzero_si256(), _mm256_setzero_si256() };
    return a;
}

static inline void acc_mul256(acc512 *a, __m256i x, __m256i h, __m256i hk)
{
    __m256i xk = _mm256_xor_si256(x, _mm256_shuffle_epi32(x, 0x4e));
    a->lo  = _mm256_xor_si256(a->lo,  _mm256_clmulepi64_epi128(x, h, 0x00));
    a->hi  = _mm256_xor_si256(a->hi,  _mm256_clmulepi64_epi128(x, h, 0x11));
    a->mid = _mm256_xor_si256(a->mid, _mm256_clmulepi64_epi128(xk, hk, 0x00));
}

static inline __m128i fold128(__m256i x)
{
    return _mm_xor_si128(_mm256_castsi256_si128(x), _mm256_extracti128_si256(x, 1));
}

static inline __m128i reduce512(acc512 a)
{
    acc256 b = { fold128(a.lo), fold128(a.hi), fold128(a.mid) };
    return reduce(b);
}

static inline __m256i bswap256(__m256i x)
{
    const __m256i rev = _mm256_broadcastsi128_si256(
        _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15));
    return _mm256_shuffle_epi8(x, rev);
}

static inline void ghash_key256_init(ghash_key256 *K, __m128i h_mem, int n)
{
    ghash_key *k = &K->k;
    k->h[0] = bswap128(h_mem);
    k->hk[0] = kara_term(k->h[0]);
    for (int e = 2; e <= n; e++) {
        int a = 1;
        while (2 * a < e)
            a *= 2;
        k->h[e - 1] = gfmul(k->h[a - 1], k->h[e - a - 1], k->hk[e - a - 1]);
        k->hk[e - 1] = kara_term(k->h[e - 1]);
    }
    if (n == AGG)
        for (int j = 0; j < AGG / 2; j++) {
            K->hp[j] = _mm256_set_m128i(k->h[AGG - 2 - 2 * j], k->h[AGG - 1 - 2 * j]);
            K->hpk[j] = _mm256_set_m128i(k->hk[AGG - 2 - 2 * j], k->hk[AGG - 1 - 2 * j]);
        }
}

static inline __m128i ghash8(const ghash_key256 *K, __m128i y, const __m256i x[AGG / 2])
{
    acc512 a = acc512_zero();
    acc_mul256(&a, _mm256_xor_si256(x[0], _mm256_zextsi128_si256(y)), K->hp[0], K->hpk[0]);
    for (int j = 1; j < AGG / 2; j++)
        acc_mul256(&a, x[j], K->hp[j], K->hpk[j]);
    return reduce512(a);
}

static inline __m128i ghash_update256(const ghash_key256 *K, __m128i y,
                                      const uint8_t *data, size_t len)
{
    __m256i x[AGG / 2];
    size_t i = 0;

    for (; i + 16 * AGG <= len; i += 16 * AGG) {
        for (int j = 0; j < AGG / 2; j++)
            x[j] = bswap256(_mm256_loadu_si256((const __m256i *)(data + i + 32 * j)));
        y = ghash8(K, y, x);
    }
    return ghash_tail(&K->k, y, data + i, len - i);
}

static inline __m128i ghash_final(const ghash_key256 *K, __m128i y,
                                  size_t aadlen, size_t ctlen)
{
    __m128i len = ghash_lenblock(aadlen, ctlen);
    return bswap128(ghash_blocks(&K->k, y, &len, 1));
}

static void v3_ghash(const uint8_t h[16], const uint8_t *aad, size_t aadlen,
                     const uint8_t *ct, size_t ctlen, uint8_t out[16])
{
    ghash_key256 K;
    ghash_key256_init(&K, _mm_loadu_si128((const __m128i *)h), ghash_npowers(aadlen, ctlen));

    __m128i y = _mm_setzero_si128();
    y = ghash_update256(&K, y, aad, aadlen);
    y = ghash_update256(&K, y, ct, ctlen);
    _mm_storeu_si128((__m128i *)out, ghash_final(&K, y, aadlen, ctlen));
}

static inline __m256i keystream2(snowv256 *s)
{
    __m128i z0 = snowv_keystream(s);
    __m128i z1 = snowv_keystream(s);
    return _mm256_set_m128i(z1, z0);
}

static inline __m128i gcm_start(snowv256 *s, ghash_key256 *K, __m128i *mask,
                                const uint8_t *key, const uint8_t *iv,
                                const uint8_t *aad, size_t aadlen, size_t len)
{
    snowv_setup(s, key, iv, 1);
    __m128i h = snowv_keystream(s);
    *mask = snowv_keystream(s);
    ghash_key256_init(K, h, ghash_npowers(aadlen, len));
    return ghash_update256(K, _mm_setzero_si128(), aad, aadlen);
}

static int v3_encrypt(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                      const uint8_t *aad, size_t aadlen, const uint8_t *pt, size_t len,
                      uint8_t *ct, uint8_t tag[AEAD_TAG_BYTES])
{
    snowv256 s;
    ghash_key256 K;
    __m128i mask;
    __m128i y = gcm_start(&s, &K, &mask, key, iv, aad, aadlen, len);
    size_t i = 0;

    if (len >= 16 * AGG) {
        __m256i c[AGG / 2];

        for (int j = 0; j < AGG / 2; j++) {
            __m256i o = _mm256_xor_si256(_mm256_loadu_si256((const __m256i *)(pt + 32 * j)),
                                         keystream2(&s));
            _mm256_storeu_si256((__m256i *)(ct + 32 * j), o);
            c[j] = bswap256(o);
        }

        for (i = 16 * AGG; i + 16 * AGG <= len; i += 16 * AGG) {
            MCA_BEGIN("v3_enc");
            acc512 a = acc512_zero();
            for (int j = 0; j < AGG / 2; j++) {
                __m256i x = j ? c[j] : _mm256_xor_si256(c[0], _mm256_zextsi128_si256(y));
                __m256i o = _mm256_xor_si256(
                    _mm256_loadu_si256((const __m256i *)(pt + i + 32 * j)), keystream2(&s));
                acc_mul256(&a, x, K.hp[j], K.hpk[j]);
                _mm256_storeu_si256((__m256i *)(ct + i + 32 * j), o);
                c[j] = bswap256(o);
            }
            y = reduce512(a);
            MCA_END("v3_enc");
        }

        y = ghash8(&K, y, c);
    }

    snowv_xor(&s, pt + i, ct + i, len - i);
    y = ghash_tail(&K.k, y, ct + i, len - i);

    _mm_storeu_si128((__m128i *)tag, _mm_xor_si128(ghash_final(&K, y, aadlen, len), mask));
    return 0;
}

static int v3_decrypt(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                      const uint8_t *aad, size_t aadlen, const uint8_t *ct, size_t len,
                      const uint8_t tag[AEAD_TAG_BYTES], uint8_t *pt)
{
    snowv256 s;
    ghash_key256 K;
    __m128i mask;
    __m128i y = gcm_start(&s, &K, &mask, key, iv, aad, aadlen, len);
    size_t i = 0;

    for (; i + 16 * AGG <= len; i += 16 * AGG) {
        MCA_BEGIN("v3_dec");
        acc512 a = acc512_zero();
        for (int j = 0; j < AGG / 2; j++) {
            __m256i o = _mm256_loadu_si256((const __m256i *)(ct + i + 32 * j));
            __m256i x = bswap256(o);
            if (!j)
                x = _mm256_xor_si256(x, _mm256_zextsi128_si256(y));
            acc_mul256(&a, x, K.hp[j], K.hpk[j]);
            _mm256_storeu_si256((__m256i *)(pt + i + 32 * j),
                                _mm256_xor_si256(o, keystream2(&s)));
        }
        y = reduce512(a);
        MCA_END("v3_dec");
    }

    y = ghash_tail(&K.k, y, ct + i, len - i);
    snowv_xor(&s, ct + i, pt + i, len - i);

    __m128i d = _mm_xor_si128(_mm_xor_si128(ghash_final(&K, y, aadlen, len), mask),
                              _mm_loadu_si128((const __m128i *)tag));
    if (!_mm_testz_si128(d, d)) {
        if (len)
            memset(pt, 0, len);
        return -1;
    }
    return 0;
}

static void v3_keystream(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                         uint8_t *out, size_t len)
{
    snowv256 s;
    snowv_setup(&s, key, iv, 0);
    snowv_fill(&s, out, len);
}

const aead_impl impl_v3 = {
    .name = "v3",
    .desc = "Single pass: fused keystream and GHASH, 256-bit VPCLMULQDQ, stitching",
    .kind = IMPL_SNOWV,
    .features = FEAT_AESNI | FEAT_PCLMUL | FEAT_AVX2 | FEAT_VPCLMUL,
    .ivlen = 16,
    .encrypt = v3_encrypt,
    .decrypt = v3_decrypt,
    .keystream = v3_keystream,
    .ghash = v3_ghash,
};
