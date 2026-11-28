/*
 * kat_gen — gera vetores de referência para o selftest do KAT, no formato de
 * tests/vectors/, calculados com OpenSSL EVP diretamente (não passa por
 * src/baselines/ossl.c, para não testar o baseline contra ele mesmo).
 *
 *   AES-256-GCM, IV de 12 bytes, pt e aad de vários tamanhos  (type = aead)
 *     com h = AES_K(0) e mask = AES_K(IV || 0^31 || 1) em 3 de cada 4
 *     registros (exercita a checagem GHASH do leitor contra a tag do OpenSSL)
 *   AES-256-CTR, IV de 16 bytes                              (type = keystream)
 *
 * Determinístico: entradas do PRNG de support/util.h com semente fixa.
 * Alterna estilos de escrita (hex corrido x bytes separados por espaço,
 * campo vazio omitido x `campo =`) para exercitar o leitor.
 *
 *   kat_gen > build/kat_baseline.txt
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/evp.h>

#include "util.h"

#define SEED 0x4b41542d53454544ULL   /* fixa: o arquivo gerado é sempre igual */

static const size_t pt_lens[]  = { 0, 1, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128,
                                   129, 255, 256, 257, 1024, 1500, 4096 + 3 };
static const size_t aad_lens[] = { 0, 1, 16, 20, 33 };
/* registros extras: aad longo, com e sem pt */
static const size_t xaad_lens[] = { 255, 256, 1024 };
static const size_t xpt_lens[]  = { 0, 17 };
static const size_t ks_lens[]  = { 1, 15, 16, 17, 63, 64, 65, 100, 128, 1000, 4096 + 3 };

#define N(a) (sizeof a / sizeof *a)

static int rec_no;

static void die(const char *m)
{
    fprintf(stderr, "kat_gen: %s\n", m);
    exit(1);
}

static void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p)
        die("sem memória");
    return p;
}

/* Escreve `nome = hex`, quebrando linhas longas com continuação indentada.
 * spaced: bytes separados por espaço, 16 por linha (como num PDF). */
static void put_hex(const char *field, const uint8_t *b, size_t n, int spaced)
{
    size_t per = spaced ? 16 : 32;
    printf("%-4s =", field);
    for (size_t i = 0; i < n; i++) {
        if (i % per == 0)
            fputs(i ? "\n      " : " ", stdout);
        else if (spaced)
            putchar(' ');
        printf("%02x", b[i]);
    }
    putchar('\n');
}

/* Campo opcional vazio: alterna entre omitir e escrever `campo =`. */
static void put_opt(const char *field, const uint8_t *b, size_t n, int spaced)
{
    if (n || rec_no % 2)
        put_hex(field, b, n, spaced);
}

static void gcm(rng_t *r, size_t aadlen, size_t len)
{
    uint8_t key[32], iv[12], tag[16];
    uint8_t *aad = xmalloc(aadlen), *pt = xmalloc(len), *ct = xmalloc(len + 16);
    int outl, spaced = rec_no % 3 == 1;

    rng_bytes(r, key, sizeof key);
    rng_bytes(r, iv, sizeof iv);
    rng_bytes(r, aad, aadlen);
    rng_bytes(r, pt, len);

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx ||
        EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) != 1 ||
        EVP_EncryptInit_ex(ctx, NULL, NULL, key, iv) != 1 ||
        (aadlen && EVP_EncryptUpdate(ctx, NULL, &outl, aad, (int)aadlen) != 1) ||
        (len && EVP_EncryptUpdate(ctx, ct, &outl, pt, (int)len) != 1) ||
        EVP_EncryptFinal_ex(ctx, ct + len, &outl) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag) != 1)
        die("EVP AES-256-GCM falhou");
    EVP_CIPHER_CTX_free(ctx);

    /* h e mask: blocos AES-ECB, como no GCM com IV de 96 bits */
    uint8_t blk[2][16] = { { 0 } }, hm[2][16];
    memcpy(blk[1], iv, 12);
    blk[1][15] = 1;
    if (!(ctx = EVP_CIPHER_CTX_new()) ||
        EVP_EncryptInit_ex(ctx, EVP_aes_256_ecb(), NULL, key, NULL) != 1 ||
        EVP_CIPHER_CTX_set_padding(ctx, 0) != 1 ||
        EVP_EncryptUpdate(ctx, hm[0], &outl, blk[0], 32) != 1 || outl != 32)
        die("EVP AES-256-ECB falhou");
    EVP_CIPHER_CTX_free(ctx);

    printf("type = aead\nname = aes256gcm aad=%zu pt=%zu\n", aadlen, len);
    put_hex("key", key, sizeof key, spaced);
    put_hex("iv", iv, sizeof iv, spaced);
    put_opt("aad", aad, aadlen, spaced);
    put_opt("pt", pt, len, spaced);
    put_opt("ct", ct, len, spaced);
    put_hex("tag", tag, sizeof tag, spaced);
    if (rec_no % 4 != 1) {
        put_hex("h", hm[0], 16, spaced);
        put_hex("mask", hm[1], 16, spaced);
    }
    putchar('\n');
    rec_no++;
    free(aad);
    free(pt);
    free(ct);
}

static void ctr(rng_t *r, size_t len)
{
    uint8_t key[32], iv[16];
    uint8_t *ks = xmalloc(len);
    int outl, spaced = rec_no % 3 == 1;

    rng_bytes(r, key, sizeof key);
    rng_bytes(r, iv, sizeof iv);
    memset(ks, 0, len);

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx ||
        EVP_EncryptInit_ex(ctx, EVP_aes_256_ctr(), NULL, key, iv) != 1 ||
        EVP_EncryptUpdate(ctx, ks, &outl, ks, (int)len) != 1 || (size_t)outl != len)
        die("EVP AES-256-CTR falhou");
    EVP_CIPHER_CTX_free(ctx);

    printf("type = keystream\nname = aes256ctr ks=%zu\n", len);
    put_hex("key", key, sizeof key, spaced);
    put_hex("iv", iv, sizeof iv, spaced);
    put_hex("ks", ks, len, spaced);
    putchar('\n');
    rec_no++;
    free(ks);
}

int main(void)
{
    rng_t r;
    rng_seed(&r, SEED);

    printf("# Gerado por build/kat_gen (OpenSSL EVP direto) — NÃO EDITAR.\n"
           "# Referência para o selftest do KAT (make kat-selftest): AES-256-GCM\n"
           "# com IV de 12 bytes e keystream AES-256-CTR com IV de 16 bytes.\n"
           "# Use com --impl ossl-aes256gcm. Semente 0x%016llx.\n\n",
           (unsigned long long)SEED);

    for (size_t i = 0; i < N(pt_lens); i++)
        for (size_t j = 0; j < N(aad_lens); j++)
            gcm(&r, aad_lens[j], pt_lens[i]);
    for (size_t i = 0; i < N(xaad_lens); i++)
        for (size_t j = 0; j < N(xpt_lens); j++)
            gcm(&r, xaad_lens[i], xpt_lens[j]);
    for (size_t i = 0; i < N(ks_lens); i++)
        ctr(&r, ks_lens[i]);

    if (fflush(stdout) != 0 || ferror(stdout))
        die("erro de escrita");
    return 0;
}
