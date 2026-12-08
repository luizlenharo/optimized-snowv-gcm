#ifndef BENCH_BREAKDOWN_H
#define BENCH_BREAKDOWN_H

#include <stdint.h>

void bd_v3_setup(const uint8_t key[32], const uint8_t iv[16], uint8_t out[32]);

void bd_v2_powers(const uint8_t h[16], int n, uint8_t out[16]);
void bd_v3_powers(const uint8_t h[16], int n, uint8_t out[16]);

void bd_gfmul(const uint8_t a[16], const uint8_t b[16], uint8_t out[16]);

#endif
