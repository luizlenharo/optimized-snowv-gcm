#ifndef KAT_VECFILE_H
#define KAT_VECFILE_H

#include <stddef.h>
#include <stdint.h>

#include "snowv_gcm.h"

typedef enum { VEC_AEAD, VEC_KEYSTREAM } vec_type;

typedef struct {
    vec_type type;
    char     name[128];
    char     where[300];
    int      iv_line;
    uint8_t  key[AEAD_KEY_BYTES];
    uint8_t  iv[AEAD_IV_BYTES];
    size_t   ivlen;
    uint8_t *aad, *pt, *ct, *ks;
    size_t   aadlen, len, kslen;
    uint8_t  tag[AEAD_TAG_BYTES];
    int      has_hm;
    uint8_t  h[16], mask[16];
} vec_t;

typedef struct {
    vec_t *v;
    size_t n, cap;
} vec_list;

int vec_load(const char *path, vec_list *out);

void vec_free(vec_list *l);

#endif
