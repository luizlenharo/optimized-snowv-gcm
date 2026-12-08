#include "snowv_gcm.h"

extern const aead_impl impl_ossl_aes256gcm;
extern const aead_impl impl_ossl_chacha20poly1305;

extern const aead_impl impl_v0;
extern const aead_impl impl_v1;
extern const aead_impl impl_v2;
extern const aead_impl impl_v3;

const aead_impl *const aead_versions[] = {
    &impl_v0,
    &impl_v1,
    &impl_v2,
    &impl_v3,
    NULL,
};

const aead_impl *const aead_baselines[] = {
    &impl_ossl_aes256gcm,
    &impl_ossl_chacha20poly1305,
    NULL,
};
