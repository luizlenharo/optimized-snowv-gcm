/* Utilidades comuns aos harnesses (testes e benchmark). */
#ifndef SUPPORT_UTIL_H
#define SUPPORT_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/*
 * Decodifica hex em `out` (no máximo `max` bytes). Ignora espaços, tabs,
 * quebras de linha e um prefixo "0x" opcional no início. Devolve o número de bytes
 * escritos ou -1 em caso de dígito inválido, quantidade ímpar ou estouro.
 */
long hex_decode(const char *hex, uint8_t *out, size_t max);

/* Escreve "label: aabbcc...\n" em f. */
void hex_print(FILE *f, const char *label, const uint8_t *buf, size_t len);

/* Imprime os dois buffers e marca o primeiro byte diferente. */
void hex_diff(FILE *f, const char *label, const uint8_t *got,
              const uint8_t *want, size_t len);

/* PRNG determinístico (xoshiro256**) — só para gerar entradas de teste. */
typedef struct { uint64_t s[4]; } rng_t;

void     rng_seed(rng_t *r, uint64_t seed);
uint64_t rng_u64(rng_t *r);
uint64_t rng_below(rng_t *r, uint64_t n);    /* uniforme em [0, n); 0 se n == 0 */
void     rng_bytes(rng_t *r, uint8_t *out, size_t len);

/* Semente de $SEED se definida, senão derivada do relógio. */
uint64_t seed_from_env(void);

#endif
