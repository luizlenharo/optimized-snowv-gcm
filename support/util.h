#ifndef SUPPORT_UTIL_H
#define SUPPORT_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

long hex_decode(const char *hex, uint8_t *out, size_t max);

void hex_print(FILE *f, const char *label, const uint8_t *buf, size_t len);

void hex_diff(FILE *f, const char *label, const uint8_t *got,
              const uint8_t *want, size_t len);

typedef struct { uint64_t s[4]; } rng_t;

void     rng_seed(rng_t *r, uint64_t seed);
uint64_t rng_u64(rng_t *r);
uint64_t rng_below(rng_t *r, uint64_t n);
void     rng_bytes(rng_t *r, uint8_t *out, size_t len);

uint64_t seed_from_env(void);

#endif
