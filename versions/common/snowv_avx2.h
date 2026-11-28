/*
 * snowv_avx2.h — núcleo SNOW-V em AES-NI/AVX2 (Apêndice E do artigo, struct
 * SnowV256), compartilhado pelas versões que só diferem no GHASH (v1, v2).
 * Tudo static inline: cada versão compila sua própria cópia, com as flags
 * de ISA dela (-maes -mavx2 no mínimo).
 *
 * Diferenças em relação ao código do artigo:
 *   - C11 em vez de C++ (struct + funções em vez de métodos e template);
 *     constantes montadas dentro das funções, porque em C um inicializador
 *     global de __m256i não é expressão constante;
 *   - o último bloco parcial passa por um buffer de 16 bytes: o artigo lê e
 *     escreve blocos inteiros e exige 16 bytes de folga nos buffers, o que o
 *     contrato de include/snowv_gcm.h não dá.
 */
#ifndef SNOWV_AVX2_H
#define SNOWV_AVX2_H

#include <immintrin.h>
#include <stdint.h>
#include <string.h>

#include "../../analysis/mca_markers.h"   /* no-op sem -DMCA_MARKERS */

typedef struct {
    __m256i hi, lo;          /* LFSR: lo = (a7..a0, b7..b0), hi = (a15..a8, b15..b8) */
    __m128i R1, R2, R3;      /* FSM */
} snowv256;

/* z = próximo bloco de keystream; avança LFSR (8 passos de uma vez) e FSM. */
static inline __m128i snowv_keystream(snowv256 *s)
{
    /* α (metade A) e β (metade B): 0x990f e 0xc963 para mul_x; os de mul_x_inv
     * são 0xcc87 e 0xe4b1, guardados negados (0x3379, 0x1b4f) porque
     * _mm256_sign_epi16 os nega de volta nas lanes cujo bit 0 era 1. */
    const __m256i mul = _mm256_blend_epi32(_mm256_set1_epi16(0x990f),
                                           _mm256_set1_epi16((short)0xc963), 0xf0);
    const __m256i inv = _mm256_blend_epi32(_mm256_set1_epi16(0x3379),
                                           _mm256_set1_epi16(0x1b4f), 0xf0);
    const __m128i sigma = _mm_set_epi8(15, 11, 7, 3, 14, 10, 6, 2,
                                       13, 9, 5, 1, 12, 8, 4, 0);
    const __m128i zero = _mm_setzero_si128();

    /* T1 e T2 saem do estado antes da atualização do LFSR */
    __m128i T1 = _mm256_extracti128_si256(s->hi, 1);
    __m128i T2 = _mm256_castsi256_si128(s->lo);

    /* LFSR */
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

    /* saída */
    __m128i z = _mm_xor_si128(s->R2, _mm_add_epi32(s->R1, T1));

    /* FSM: R3 e R2 novos antes de R1, que usa os antigos */
    __m128i R3new = _mm_aesenc_si128(s->R2, zero);
    __m128i R2new = _mm_aesenc_si128(s->R1, zero);
    s->R1 = _mm_shuffle_epi8(_mm_add_epi32(s->R2, _mm_xor_si128(s->R3, T2)), sigma);
    s->R3 = R3new;
    s->R2 = R2new;
    return z;
}

/* No modo AEAD (seção 4, eq. 12) b7..b0 recebem "AlexEkd JingThom" em vez de zero. */
static inline void snowv_setup(snowv256 *s, const uint8_t key[32], const uint8_t iv[16],
                               int aead)
{
    s->R1 = s->R2 = s->R3 = _mm_setzero_si128();
    s->hi = _mm256_loadu_si256((const __m256i *)key);
    s->lo = _mm256_zextsi128_si256(_mm_loadu_si128((const __m128i *)iv));
    if (aead)
        s->lo = _mm256_inserti128_si256(s->lo,
                                        _mm_loadu_si128((const __m128i *)"AlexEkd JingThom"), 1);

    /* z sai ANTES de ler s->hi: snowv_keystream atualiza s->hi, e em
     * xor(s->hi, f(s)) a ordem de avaliação dos operandos não é especificada
     * em C (o gcc chamava f primeiro e acertava; o clang lia o s->hi antigo). */
    for (int i = 0; i < 15; i++) {
        __m128i z = snowv_keystream(s);
        s->hi = _mm256_xor_si256(s->hi, _mm256_zextsi128_si256(z));
    }

    s->R1 = _mm_xor_si128(s->R1, _mm_loadu_si128((const __m128i *)(key + 0)));
    __m128i z = snowv_keystream(s);
    s->hi = _mm256_xor_si256(s->hi, _mm256_zextsi128_si256(z));
    s->R1 = _mm_xor_si128(s->R1, _mm_loadu_si128((const __m128i *)(key + 16)));
}

/* out = in XOR keystream; in == out permitido. Não toca bytes além de len. */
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

/* out = len bytes de keystream bruto. */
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

/* Inverte a ordem dos 16 bytes (domínio refletido do GHASH com PCLMULQDQ). */
static inline __m128i bswap128(__m128i x)
{
    return _mm_shuffle_epi8(x, _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7,
                                            8, 9, 10, 11, 12, 13, 14, 15));
}

#endif
