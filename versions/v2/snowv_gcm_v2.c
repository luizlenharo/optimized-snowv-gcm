/*
 * v2 — SNOW-V-GCM com GHASH agregado. O SNOW-V e as duas passadas são os da
 * v1 (versions/common/snowv_avx2.h); muda só o GHASH:
 *
 *   - potências H^1..H^8 pré-calculadas por pacote (H = z(0) depende de chave
 *     e IV, então não há o que reaproveitar entre pacotes); calculam-se só as
 *     que o pacote usa, para não pesar em mensagens curtas;
 *   - 8 blocos por vez pela forma agregada do Horner:
 *         Y' = (Y ^ X1)·H^8 ^ X2·H^7 ^ ... ^ X8·H
 *     os 8 produtos de 256 bits são somados sem reduzir e a soma passa por
 *     UMA redução (a redução é linear, então reduzir a soma = somar as
 *     reduções). Isso quebra a cadeia de dependência da v1, em que cada bloco
 *     espera a multiplicação e a redução do anterior;
 *   - cada produto 128×128 com Karatsuba: 3 PCLMULQDQ em vez de 4. O termo
 *     (H.hi ^ H.lo) de cada potência também é pré-calculado;
 *   - o resto (< 8 blocos) de AAD e de texto cifrado vai num grupo menor, com
 *     H^k..H^1, também com uma redução só.
 *
 * Domínio e redução são os da v1 (Intel, Gueron e Kounavis, fig. 5). As
 * peças do GHASH agregado ficam em versions/common/ghash_clmul.h (a v3 as
 * reaproveita); aqui só o cálculo das potências e a montagem.
 */
#include <immintrin.h>
#include <string.h>

#include "snowv_gcm.h"
#include "../common/ghash_clmul.h"
#include "../common/snowv_avx2.h"

/* ---- GHASH agregado ---- */

/* Calcula H^1..H^n (n ≤ AGG) a partir de H em ordem de memória. */
static inline void ghash_key_init(ghash_key *K, __m128i h_mem, int n)
{
    K->h[0] = bswap128(h_mem);
    K->hk[0] = kara_term(K->h[0]);
    for (int i = 1; i < n; i++) {            /* H^(i+1) = H^i · H, em série */
        K->h[i] = gfmul(K->h[i - 1], K->h[0], K->hk[0]);
        K->hk[i] = kara_term(K->h[i]);
    }
}

/* GHASH_H(A, C) com H e resultado na ordem de bytes normal (memória). */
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

/* ---- SNOW-V-GCM ---- */

static int v2_encrypt(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                      const uint8_t *aad, size_t aadlen, const uint8_t *pt, size_t len,
                      uint8_t *ct, uint8_t tag[AEAD_TAG_BYTES])
{
    snowv256 s;
    snowv_setup(&s, key, iv, 1);
    __m128i h = snowv_keystream(&s);          /* z(0): chave do GHASH */
    __m128i mask = snowv_keystream(&s);       /* z(1): máscara da tag */

    snowv_xor(&s, pt, ct, len);                               /* passada 1 */
    __m128i t = _mm_xor_si128(ghash(h, aad, aadlen, ct, len), mask);  /* passada 2 */
    _mm_storeu_si128((__m128i *)tag, t);
    return 0;
}

/* Confere a tag antes de escrever pt, então ct == pt é seguro. */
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
    if (!_mm_testz_si128(d, d)) {             /* tempo constante nos 16 bytes */
        if (len)
            memset(pt, 0, len);
        return -1;
    }

    snowv_xor(&s, ct, pt, len);
    return 0;
}

/* Keystream do modo puro: igual ao da v1 (o SNOW-V não mudou). */
static void v2_keystream(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                         uint8_t *out, size_t len)
{
    snowv256 s;
    snowv_setup(&s, key, iv, 0);
    snowv_fill(&s, out, len);
}

const aead_impl impl_v2 = {
    .name = "v2",
    .desc = "v1 com GHASH agregado: Karatsuba, H^1..H^8, 1 redução a cada 8 blocos",
    .kind = IMPL_SNOWV,
    .features = FEAT_AESNI | FEAT_PCLMUL | FEAT_AVX2,
    .ivlen = 16,
    .encrypt = v2_encrypt,
    .decrypt = v2_decrypt,
    .keystream = v2_keystream,
    .ghash = v2_ghash,
};
