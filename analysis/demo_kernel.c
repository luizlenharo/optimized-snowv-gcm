/*
 * demo_kernel.c — laço quente de demonstração para o pipeline de análise
 * (mca.sh / uica.sh). NÃO é SNOW-V nem GHASH corretos: só imita o mix de
 * instruções que a v3 terá (VAES + VPCLMULQDQ 256 bits + XORs + load/store),
 * para provar que as ferramentas funcionam antes de existir qualquer versão.
 *
 * Por iteração (32 bytes = 2 blocos de 128 bits):
 *   - 1 load 256 bits de entrada, 1 store 256 bits de saída;
 *   - 2 x VAESENC (imitando as duas rodadas AES da FSM do SNOW-V);
 *   - 3 produtos parciais VPCLMULQDQ (Karatsuba: lo, hi, meio) sobre o
 *     acumulador do GHASH, sem redução (adiada, como na v2/v3);
 *   - XORs de combinação.
 *
 * Compilar só com: -maes -mpclmul -mavx2 -mvaes -mvpclmulqdq
 */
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

        /* "FSM": duas rodadas AES encadeadas, keystream = x ^ r1 ^ r2 */
        __m256i t = _mm256_aesenc_epi128(r1, r2);
        r2 = _mm256_aesenc_epi128(r2, x);
        r1 = t;
        __m256i c = _mm256_xor_si256(x, _mm256_xor_si256(r1, r2));
        _mm256_storeu_si256((__m256i *)(out + 32 * i), c);

        /* GHASH agregado: Karatsuba sem redução, acumula lo/hi/meio */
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
