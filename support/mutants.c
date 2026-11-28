/*
 * Mutantes: implementações erradas de propósito, construídas sobre uma base
 * correta. Cada harness tem um selftest que exige que todo mutante relevante
 * seja reprovado. Descrição dos tipos em impls.h.
 */
#include <stdio.h>
#include <string.h>

#include "impls.h"

enum { M_ZEROS, M_TAGFLIP, M_PARTIAL, M_NOAAD, M_IVTRUNC, M_ACCEPTALL, M_KSFLIP, M_COUNT };

const char *const mutant_kinds[] = {
    "zeros", "tagflip", "partial", "noaad", "ivtrunc", "acceptall", "ksflip", NULL,
};

static const aead_impl *base[M_COUNT];
static aead_impl slot[M_COUNT];
static char names[M_COUNT][96];

#define ENC_ARGS const uint8_t key[32], const uint8_t iv[16], const uint8_t *aad, \
                 size_t aadlen, const uint8_t *pt, size_t len, uint8_t *ct, uint8_t tag[16]
#define DEC_ARGS const uint8_t key[32], const uint8_t iv[16], const uint8_t *aad, \
                 size_t aadlen, const uint8_t *ct, size_t len, const uint8_t tag[16], uint8_t *pt

/* zeros */
static int zeros_enc(ENC_ARGS)
{
    (void)key; (void)iv; (void)aad; (void)aadlen; (void)pt;
    if (len)
        memset(ct, 0, len);
    memset(tag, 0, 16);
    return 0;
}

/* tagflip */
static int tagflip_enc(ENC_ARGS)
{
    int r = base[M_TAGFLIP]->encrypt(key, iv, aad, aadlen, pt, len, ct, tag);
    tag[15] ^= 0x01;
    return r;
}

/* partial */
static int partial_enc(ENC_ARGS)
{
    int r = base[M_PARTIAL]->encrypt(key, iv, aad, aadlen, pt, len, ct, tag);
    if (len % 16)
        ct[len - 1] ^= 0x80;
    return r;
}

/* noaad: consistente consigo mesmo (ida e volta passa), errado contra a base. */
static int noaad_enc(ENC_ARGS)
{
    (void)aad; (void)aadlen;
    return base[M_NOAAD]->encrypt(key, iv, NULL, 0, pt, len, ct, tag);
}
static int noaad_dec(DEC_ARGS)
{
    (void)aad; (void)aadlen;
    return base[M_NOAAD]->decrypt(key, iv, NULL, 0, ct, len, tag, pt);
}

/* ivtrunc */
static void trunc_iv(const uint8_t iv[16], uint8_t out[16])
{
    memcpy(out, iv, 8);
    memset(out + 8, 0, 8);
}
static int ivtrunc_enc(ENC_ARGS)
{
    uint8_t t[16];
    trunc_iv(iv, t);
    return base[M_IVTRUNC]->encrypt(key, t, aad, aadlen, pt, len, ct, tag);
}
static int ivtrunc_dec(DEC_ARGS)
{
    uint8_t t[16];
    trunc_iv(iv, t);
    return base[M_IVTRUNC]->decrypt(key, t, aad, aadlen, ct, len, tag, pt);
}
static void ivtrunc_ks(const uint8_t key[32], const uint8_t iv[16], uint8_t *out, size_t len)
{
    uint8_t t[16];
    trunc_iv(iv, t);
    base[M_IVTRUNC]->keystream(key, t, out, len);
}

/* acceptall: não verifica a tag. */
static int acceptall_dec(DEC_ARGS)
{
    (void)base[M_ACCEPTALL]->decrypt(key, iv, aad, aadlen, ct, len, tag, pt);
    return 0;
}

/* ksflip */
static void ksflip_ks(const uint8_t key[32], const uint8_t iv[16], uint8_t *out, size_t len)
{
    base[M_KSFLIP]->keystream(key, iv, out, len);
    if (len > 63)
        out[63] ^= 0x01;
}

const aead_impl *mutant_make(const char *kind, const aead_impl *b)
{
    int k;
    for (k = 0; mutant_kinds[k]; k++)
        if (strcmp(mutant_kinds[k], kind) == 0)
            break;
    if (!mutant_kinds[k])
        return NULL;

    base[k] = b;
    aead_impl m = *b;   /* por padrão herda tudo da base */
    snprintf(names[k], sizeof names[k], "mut-%s:%s", kind, b->name);
    m.name = names[k];
    m.desc = "mutante (errado de propósito)";
    m.kind = IMPL_MUTANT;
    m.ghash = NULL;

    switch (k) {
    case M_ZEROS:     m.encrypt = zeros_enc; break;
    case M_TAGFLIP:   m.encrypt = tagflip_enc; break;
    case M_PARTIAL:   m.encrypt = partial_enc; break;
    case M_NOAAD:     m.encrypt = noaad_enc; m.decrypt = noaad_dec; break;
    case M_IVTRUNC:   m.encrypt = ivtrunc_enc; m.decrypt = ivtrunc_dec;
                      m.keystream = b->keystream ? ivtrunc_ks : NULL; break;
    case M_ACCEPTALL: m.decrypt = acceptall_dec; break;
    case M_KSFLIP:    m.keystream = b->keystream ? ksflip_ks : NULL; break;
    }
    slot[k] = m;
    return &slot[k];
}
