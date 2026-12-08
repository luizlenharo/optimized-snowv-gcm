#ifndef PAPER_VEC_H
#define PAPER_VEC_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *name;
    int line;
    uint8_t h[16], mask[16], tag[16];
    const uint8_t *aad, *ct;
    size_t aadlen, ctlen;
} paper_vec;

long paper_vec_each(const char *path, int (*cb)(void *arg, const paper_vec *v), void *arg);

#endif
