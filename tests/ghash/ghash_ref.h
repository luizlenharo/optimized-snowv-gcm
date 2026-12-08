#ifndef GHASH_REF_H
#define GHASH_REF_H

#include <stddef.h>
#include <stdint.h>

void gf128_mul_ref(const uint8_t x[16], const uint8_t y[16], uint8_t z[16]);

void ghash_ref(const uint8_t h[16], const uint8_t *aad, size_t aadlen,
               const uint8_t *ct, size_t ctlen, uint8_t out[16]);

#endif
