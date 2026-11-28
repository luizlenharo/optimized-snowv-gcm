/*
 * Baselines OpenSSL atrás da mesma API das versões SNOW-V.
 *
 * Justiça da comparação: o contexto EVP fica em cache por thread e a chave só
 * é reexpandida quando muda. Com a mesma chave, cada pacote paga apenas a
 * troca de IV (nonce de 12 bytes), como num servidor real. O SNOW-V-GCM, ao
 * contrário, paga a inicialização inteira por pacote por construção — essa é
 * justamente a diferença que o objetivo 5 da proposta quantifica.
 *
 * O keystream bruto (AES-256-CTR, ChaCha20) existe para exercitar os harnesses
 * de keystream antes de existir SNOW-V; também reaproveita a chave expandida.
 */
#include <string.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>

#include "snowv_gcm.h"

typedef struct {
    EVP_CIPHER_CTX *ctx;
    uint8_t key[AEAD_KEY_BYTES];
    int keyed;     /* 1 se ctx tem `key` expandida */
    int enc;       /* direção para a qual ctx está configurado */
} ossl_state;

/* Contextos separados para AEAD e keystream (cifras diferentes). */
static _Thread_local ossl_state st_aes, st_chacha, st_aes_ctr, st_chacha_ctr;

/* Prepara ctx para (cipher, key, iv, enc), reexpandindo a chave só se preciso. */
static int prepare(ossl_state *st, const EVP_CIPHER *cipher, const uint8_t *key,
                   const uint8_t *iv, int enc)
{
    if (!st->ctx && !(st->ctx = EVP_CIPHER_CTX_new()))
        return -1;
    if (st->keyed && st->enc == enc && memcmp(st->key, key, AEAD_KEY_BYTES) == 0)
        return EVP_CipherInit_ex(st->ctx, NULL, NULL, NULL, iv, enc) == 1 ? 0 : -1;

    st->keyed = 0;
    if (EVP_CipherInit_ex(st->ctx, cipher, NULL, NULL, NULL, enc) != 1 ||
        EVP_CIPHER_CTX_ctrl(st->ctx, EVP_CTRL_AEAD_SET_IVLEN, 12, NULL) != 1 ||
        EVP_CipherInit_ex(st->ctx, NULL, NULL, key, iv, enc) != 1)
        return -1;
    memcpy(st->key, key, AEAD_KEY_BYTES);
    st->keyed = 1;
    st->enc = enc;
    return 0;
}

static int seal(ossl_state *st, const EVP_CIPHER *cipher, const uint8_t *key,
                const uint8_t *iv, const uint8_t *aad, size_t aadlen,
                const uint8_t *pt, size_t len, uint8_t *ct, uint8_t *tag)
{
    int outl;
    if (prepare(st, cipher, key, iv, 1) != 0)
        return -1;
    if (aadlen && EVP_EncryptUpdate(st->ctx, NULL, &outl, aad, (int)aadlen) != 1)
        return -1;
    if (len && EVP_EncryptUpdate(st->ctx, ct, &outl, pt, (int)len) != 1)
        return -1;
    if (EVP_EncryptFinal_ex(st->ctx, ct + len, &outl) != 1 ||
        EVP_CIPHER_CTX_ctrl(st->ctx, EVP_CTRL_AEAD_GET_TAG, AEAD_TAG_BYTES, tag) != 1)
        return -1;
    return 0;
}

static int open_(ossl_state *st, const EVP_CIPHER *cipher, const uint8_t *key,
                 const uint8_t *iv, const uint8_t *aad, size_t aadlen,
                 const uint8_t *ct, size_t len, const uint8_t *tag, uint8_t *pt)
{
    int outl, ok = 0;
    uint8_t tagbuf[AEAD_TAG_BYTES];
    memcpy(tagbuf, tag, sizeof tagbuf);   /* ctrl recebe void* não-const */

    if (prepare(st, cipher, key, iv, 0) == 0 &&
        (!aadlen || EVP_DecryptUpdate(st->ctx, NULL, &outl, aad, (int)aadlen) == 1) &&
        (!len || EVP_DecryptUpdate(st->ctx, pt, &outl, ct, (int)len) == 1) &&
        EVP_CIPHER_CTX_ctrl(st->ctx, EVP_CTRL_AEAD_SET_TAG, AEAD_TAG_BYTES, tagbuf) == 1 &&
        EVP_DecryptFinal_ex(st->ctx, pt + len, &outl) == 1)
        ok = 1;

    if (!ok) {
        if (len)
            OPENSSL_cleanse(pt, len);
        return -1;
    }
    return 0;
}

/* Keystream = cifração de zeros; mesmo cache de contexto/chave do AEAD. */
static void ctr_keystream(ossl_state *st, const EVP_CIPHER *cipher, const uint8_t *key,
                          const uint8_t *iv, uint8_t *out, size_t len)
{
    int outl, ok;
    memset(out, 0, len);
    if (!st->ctx && !(st->ctx = EVP_CIPHER_CTX_new()))
        return;
    if (st->keyed && memcmp(st->key, key, AEAD_KEY_BYTES) == 0) {
        ok = EVP_EncryptInit_ex(st->ctx, NULL, NULL, NULL, iv) == 1;
    } else {
        st->keyed = 0;
        ok = EVP_EncryptInit_ex(st->ctx, cipher, NULL, key, iv) == 1;
        if (ok) {
            memcpy(st->key, key, AEAD_KEY_BYTES);
            st->keyed = 1;
        }
    }
    if (!ok || (len && EVP_EncryptUpdate(st->ctx, out, &outl, out, (int)len) != 1))
        memset(out, 0, len);
}

/* ---- AES-256-GCM ---- */

static int aes_enc(const uint8_t key[32], const uint8_t iv[16], const uint8_t *aad,
                   size_t aadlen, const uint8_t *pt, size_t len, uint8_t *ct,
                   uint8_t tag[16])
{
    return seal(&st_aes, EVP_aes_256_gcm(), key, iv, aad, aadlen, pt, len, ct, tag);
}

static int aes_dec(const uint8_t key[32], const uint8_t iv[16], const uint8_t *aad,
                   size_t aadlen, const uint8_t *ct, size_t len,
                   const uint8_t tag[16], uint8_t *pt)
{
    return open_(&st_aes, EVP_aes_256_gcm(), key, iv, aad, aadlen, ct, len, tag, pt);
}

static void aes_ks(const uint8_t key[32], const uint8_t iv[16], uint8_t *out, size_t len)
{
    ctr_keystream(&st_aes_ctr, EVP_aes_256_ctr(), key, iv, out, len);
}

const aead_impl impl_ossl_aes256gcm = {
    .name = "ossl-aes256gcm",
    .desc = "OpenSSL AES-256-GCM (IV 12 B, chave expandida uma vez)",
    .kind = IMPL_BASELINE,
    .features = 0,
    .ivlen = 12,
    .encrypt = aes_enc,
    .decrypt = aes_dec,
    .keystream = aes_ks,
    .ghash = NULL,
};

/* ---- ChaCha20-Poly1305 ---- */

static int chacha_enc(const uint8_t key[32], const uint8_t iv[16], const uint8_t *aad,
                      size_t aadlen, const uint8_t *pt, size_t len, uint8_t *ct,
                      uint8_t tag[16])
{
    return seal(&st_chacha, EVP_chacha20_poly1305(), key, iv, aad, aadlen, pt, len, ct, tag);
}

static int chacha_dec(const uint8_t key[32], const uint8_t iv[16], const uint8_t *aad,
                      size_t aadlen, const uint8_t *ct, size_t len,
                      const uint8_t tag[16], uint8_t *pt)
{
    return open_(&st_chacha, EVP_chacha20_poly1305(), key, iv, aad, aadlen, ct, len, tag, pt);
}

static void chacha_ks(const uint8_t key[32], const uint8_t iv[16], uint8_t *out, size_t len)
{
    ctr_keystream(&st_chacha_ctr, EVP_chacha20(), key, iv, out, len);
}

const aead_impl impl_ossl_chacha20poly1305 = {
    .name = "ossl-chacha20poly1305",
    .desc = "OpenSSL ChaCha20-Poly1305 (IV 12 B, chave reaproveitada)",
    .kind = IMPL_BASELINE,
    .features = 0,
    .ivlen = 12,
    .encrypt = chacha_enc,
    .decrypt = chacha_dec,
    .keystream = chacha_ks,
    .ghash = NULL,
};
