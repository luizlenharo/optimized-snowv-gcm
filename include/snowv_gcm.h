#ifndef SNOWV_GCM_H
#define SNOWV_GCM_H

#include <stddef.h>
#include <stdint.h>

#define AEAD_KEY_BYTES 32
#define AEAD_IV_BYTES  16
#define AEAD_TAG_BYTES 16

enum {
    FEAT_AESNI   = 1u << 0,
    FEAT_PCLMUL  = 1u << 1,
    FEAT_AVX2    = 1u << 2,
    FEAT_VAES    = 1u << 3,
    FEAT_VPCLMUL = 1u << 4,
};

typedef enum {
    IMPL_SNOWV,
    IMPL_BASELINE,
    IMPL_MUTANT,
} impl_kind;

typedef int (*aead_encrypt_fn)(const uint8_t key[AEAD_KEY_BYTES],
                               const uint8_t iv[AEAD_IV_BYTES],
                               const uint8_t *aad, size_t aadlen,
                               const uint8_t *pt, size_t len,
                               uint8_t *ct, uint8_t tag[AEAD_TAG_BYTES]);

typedef int (*aead_decrypt_fn)(const uint8_t key[AEAD_KEY_BYTES],
                               const uint8_t iv[AEAD_IV_BYTES],
                               const uint8_t *aad, size_t aadlen,
                               const uint8_t *ct, size_t len,
                               const uint8_t tag[AEAD_TAG_BYTES],
                               uint8_t *pt);

typedef void (*keystream_fn)(const uint8_t key[AEAD_KEY_BYTES],
                             const uint8_t iv[AEAD_IV_BYTES],
                             uint8_t *out, size_t len);

typedef void (*ghash_fn)(const uint8_t h[16],
                         const uint8_t *aad, size_t aadlen,
                         const uint8_t *ct, size_t ctlen,
                         uint8_t out[16]);

typedef struct aead_impl {
    const char     *name;
    const char     *desc;
    impl_kind       kind;
    unsigned        features;
    size_t          ivlen;
    aead_encrypt_fn encrypt;
    aead_decrypt_fn decrypt;
    keystream_fn    keystream;
    ghash_fn        ghash;
} aead_impl;

extern const aead_impl *const aead_versions[];
extern const aead_impl *const aead_baselines[];

unsigned cpu_features(void);

int impl_supported(const aead_impl *impl);

#endif
