/*
 * v1 — SNOW-V-GCM com SIMD, reproduzindo o artigo: SNOW-V em AES-NI/AVX2
 * (Apêndice E; núcleo em versions/common/snowv_avx2.h) + GHASH simples com
 * PCLMULQDQ, em duas passadas (primeiro cifra tudo, depois autentica o texto
 * cifrado).
 *
 * Diferenças em relação ao SNOW-V-GCM do Apêndice E (as do núcleo SNOW-V
 * estão em snowv_avx2.h):
 *   - o decrypt do artigo troca os argumentos de SNOWV_ENCDEC (escreve no
 *     texto cifrado); aqui pt = ct XOR keystream;
 *   - na falha da tag, zera pt e devolve -1 (contrato).
 *
 * GHASH: o artigo usa "qualquer implementação externa". Aqui é o gfmul do
 * white paper da Intel (Gueron e Kounavis, "Intel Carry-Less Multiplication
 * Instruction and its Usage for Computing the GCM Mode", fig. 5): quatro
 * PCLMULQDQ por bloco (schoolbook), deslocamento de 1 bit por causa da
 * reflexão e redução por deslocamentos. Os blocos entram com os bytes
 * invertidos e Y fica nesse domínio até o fim. Um produto e uma redução por
 * bloco: a v2 é que agrega 8 blocos por redução.
 */
#include <immintrin.h>
#include <string.h>

#include "snowv_gcm.h"
#include "../common/snowv_avx2.h"

/* ---- GHASH com PCLMULQDQ ---- */

/* a · b em GF(2^128), operandos e resultado com os bytes invertidos (Intel, fig. 5). */
static inline __m128i gfmul(__m128i a, __m128i b)
{
    __m128i t2, t3, t4, t5, t6, t7, t8, t9;

    /* produto de 256 bits t6:t3, schoolbook */
    t3 = _mm_clmulepi64_si128(a, b, 0x00);
    t4 = _mm_clmulepi64_si128(a, b, 0x10);
    t5 = _mm_clmulepi64_si128(a, b, 0x01);
    t6 = _mm_clmulepi64_si128(a, b, 0x11);
    t4 = _mm_xor_si128(t4, t5);
    t5 = _mm_slli_si128(t4, 8);
    t4 = _mm_srli_si128(t4, 8);
    t3 = _mm_xor_si128(t3, t5);
    t6 = _mm_xor_si128(t6, t4);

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

/* Y = (Y ^ X) · H por bloco; o último, se parcial, completado com zeros. */
static inline __m128i ghash_update(__m128i h, __m128i y, const uint8_t *data, size_t len)
{
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        MCA_BEGIN("v1_ghash");
        y = gfmul(_mm_xor_si128(y, bswap128(_mm_loadu_si128((const __m128i *)(data + i)))), h);
        MCA_END("v1_ghash");
    }
    if (i < len) {
        uint8_t buf[16] = { 0 };
        memcpy(buf, data + i, len - i);
        y = gfmul(_mm_xor_si128(y, bswap128(_mm_loadu_si128((const __m128i *)buf))), h);
    }
    return y;
}

/* GHASH_H(A, C) com H e resultado na ordem de bytes normal (memória). */
static inline __m128i ghash(__m128i h_mem, const uint8_t *aad, size_t aadlen,
                            const uint8_t *ct, size_t ctlen)
{
    __m128i h = bswap128(h_mem), y = _mm_setzero_si128();

    y = ghash_update(h, y, aad, aadlen);
    y = ghash_update(h, y, ct, ctlen);
    /* [len(A)]_64 || [len(C)]_64 em bits; com os bytes invertidos, len(C) é a
     * metade baixa */
    y = gfmul(_mm_xor_si128(y, _mm_set_epi64x((long long)((uint64_t)aadlen * 8),
                                              (long long)((uint64_t)ctlen * 8))), h);
    return bswap128(y);
}

static void v1_ghash(const uint8_t h[16], const uint8_t *aad, size_t aadlen,
                     const uint8_t *ct, size_t ctlen, uint8_t out[16])
{
    _mm_storeu_si128((__m128i *)out,
                     ghash(_mm_loadu_si128((const __m128i *)h), aad, aadlen, ct, ctlen));
}

/* ---- SNOW-V-GCM ---- */

static int v1_encrypt(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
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
static int v1_decrypt(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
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

/* Keystream do modo puro (sem autenticação), a partir de z(0). */
static void v1_keystream(const uint8_t key[AEAD_KEY_BYTES], const uint8_t iv[AEAD_IV_BYTES],
                         uint8_t *out, size_t len)
{
    snowv256 s;
    snowv_setup(&s, key, iv, 0);
    snowv_fill(&s, out, len);
}

const aead_impl impl_v1 = {
    .name = "v1",
    .desc = "SNOW-V AES-NI/AVX2 (Apêndice E) + GHASH PCLMUL simples, duas passadas",
    .kind = IMPL_SNOWV,
    .features = FEAT_AESNI | FEAT_PCLMUL | FEAT_AVX2,
    .ivlen = 16,
    .encrypt = v1_encrypt,
    .decrypt = v1_decrypt,
    .keystream = v1_keystream,
    .ghash = v1_ghash,
};
