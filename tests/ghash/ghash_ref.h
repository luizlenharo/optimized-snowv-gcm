/*
 * GHASH de referência, bit a bit, escrito direto da definição do
 * NIST SP 800-38D (seção 6.3, Algoritmo 1). Oráculo de teste independente
 * para o GHASH da v0; não é código de produção (lento de propósito).
 *
 * SNOW-V-GCM (artigo, seção 4 e Apêndice D): H = z(0), máscara da tag =
 * z(1), z(2).. cifram o texto; tag = GHASH_H(A, C) XOR z(1), com o GHASH
 * exatamente do SP 800-38D: bits MSB primeiro, R = 0xE1, comprimentos em bits
 * como 64 bits big-endian, A e C completados com zeros separadamente.
 * O oráculo é validado contra o AES-256-GCM do OpenSSL e contra os 6 vetores
 * do Listing 3 (tests/ghash/ghashtest.c).
 */
#ifndef GHASH_REF_H
#define GHASH_REF_H

#include <stddef.h>
#include <stdint.h>

/* z = x · y em GF(2^128), convenção do SP 800-38D. z pode coincidir com x ou y. */
void gf128_mul_ref(const uint8_t x[16], const uint8_t y[16], uint8_t z[16]);

/*
 * out = GHASH_H(aad || 0* || ct || 0* || [8·aadlen]_64 || [8·ctlen]_64).
 * Mesma assinatura de ghash_fn (include/snowv_gcm.h); aad/ct podem ser NULL
 * com comprimento 0.
 */
void ghash_ref(const uint8_t h[16], const uint8_t *aad, size_t aadlen,
               const uint8_t *ct, size_t ctlen, uint8_t out[16]);

#endif
