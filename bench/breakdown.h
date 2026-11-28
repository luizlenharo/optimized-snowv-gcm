/*
 * Peças internas das versões expostas para o microbench de custo por pacote
 * (bench/breakdown.c, objetivo 5 da proposta).
 *
 * bench/bd_v2.c e bench/bd_v3.c incluem o .c da versão inteiro, com as
 * mesmas flags de ISA dela, e embrulham as funções static inline em funções
 * externas. Assim o código medido é o mesmo das versões, sem cópia e sem
 * mudar os fontes delas. O descritor `impl_vN` de cada .c incluído é
 * renomeado por macro para não colidir com o da libsnowv.a.
 *
 * Toda saída é gravada em memória para o compilador não descartar o cálculo.
 */
#ifndef BENCH_BREAKDOWN_H
#define BENCH_BREAKDOWN_H

#include <stdint.h>

/* snowv_setup(aead = 1) + z(0) (H) + z(1) (máscara); out = H || máscara. */
void bd_v3_setup(const uint8_t key[32], const uint8_t iv[16], uint8_t out[32]);

/* H^1..H^n a partir de H (ordem de memória); out = XOR de todas as potências
 * calculadas (e dos pares empacotados da v3 quando n = 8). */
void bd_v2_powers(const uint8_t h[16], int n, uint8_t out[16]);   /* em série */
void bd_v3_powers(const uint8_t h[16], int n, uint8_t out[16]);   /* em árvore */

/* Um produto em GF(2^128) com redução (gfmul de ghash_clmul.h): a·b. */
void bd_gfmul(const uint8_t a[16], const uint8_t b[16], uint8_t out[16]);

#endif
