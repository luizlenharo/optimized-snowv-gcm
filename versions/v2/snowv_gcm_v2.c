#include <immintrin.h>
#include <string.h>

#include "snowv_gcm.h"
#include "../common/ghash_clmul.h"
#include "../common/snowv_avx2.h"

static inline void ghash_key_init(ghash_key *K, __m128i h_mem, int n)
{
    K->h[0] = bswap128(h_mem);
    K->hk[0] = kara_term(K->h[0]);
    for (int i = 1; i < n; i++) {
        K->h[i] = gfmul(K->h[i - 1], K->h[0], K->hk[0]);
        K->hk[i] = kara_term(K->h[i]);
    }
}

static inline __m128i ghash(__m128i h_mem, const uint8_t *aad, size_t aadlen,
                            const uint8_t *ct, size_t ctlen)
{
    ghash_key K;
    ghash_key_init(&K, h_mem, ghash_npowers(aadlen, ctlen));

    __m128i y = _mm_setzero_si128();
    y = ghash_update(&K, y, aad, aadlen);
    y = ghash_update(&K, y, ct, ctlen);
    __m128i len = ghash_lenblock(aadlen, ctlen);
    y = ghash_blocks(&K, y, &len, 1);
    return bswap128(y);
}

static void v2_ghash(const uint8_t h[16], const uint8_t *aad, size_t aadlen,
                     const uint8_t *ct, size_t ctlen, uint8_t out[16])
{
    _mm_storeu_si128((__m128i *)out,
                     ghash(_mm_loadu_si128((const __m128i *)h), aad, aadlen, ct, ctlen));
}

static int v2_encrypt(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                      const uint8_t *aad, size_t aadlen, const uint8_t *pt, size_t len,
                      uint8_t *ct, uint8_t tag[AEAD_TAG_BYTES])
{
    snowv256 s;
    snowv_setup(&s, key, iv, 1);
    __m128i h = snowv_keystream(&s);
    __m128i mask = snowv_keystream(&s);

    snowv_xor(&s, pt, ct, len);
    __m128i t = _mm_xor_si128(ghash(h, aad, aadlen, ct, len), mask);
    _mm_storeu_si128((__m128i *)tag, t);
    return 0;
}

static int v2_decrypt(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                      const uint8_t *aad, size_t aadlen, const uint8_t *ct, size_t len,
                      const uint8_t tag[AEAD_TAG_BYTES], uint8_t *pt)
{
    snowv256 s;
    snowv_setup(&s, key, iv, 1);
    __m128i h = snowv_keystream(&s);
    __m128i mask = snowv_keystream(&s);

    __m128i d = _mm_xor_si128(_mm_xor_si128(ghash(h, aad, aadlen, ct, len), mask),
                              _mm_loadu_si128((const __m128i *)tag));
    if (!_mm_testz_si128(d, d)) {
        if (len)
            memset(pt, 0, len);
        return -1;
    }

    snowv_xor(&s, ct, pt, len);
    return 0;
}

static void v2_keystream(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                         uint8_t *out, size_t len)
{
    snowv256 s;
    snowv_setup(&s, key, iv, 0);
    snowv_fill(&s, out, len);
}

const aead_impl impl_v2 = {
    .name = "v2",
    .desc = "v1 with aggregated GHASH: Karatsuba, H^1..H^8, 1 reduction every 8 blocks",
    .kind = IMPL_SNOWV,
    .features = FEAT_AESNI | FEAT_PCLMUL | FEAT_AVX2,
    .ivlen = 16,
    .encrypt = v2_encrypt,
    .decrypt = v2_decrypt,
    .keystream = v2_keystream,
    .ghash = v2_ghash,
};
