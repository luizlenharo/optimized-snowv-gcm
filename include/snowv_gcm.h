/*
 * snowv_gcm.h — contrato comum entre todas as versões (v0..v3), baselines,
 * testes e benchmark.
 *
 * Toda implementação AEAD do projeto é descrita por um `aead_impl` e
 * registrada em src/registry.c. Testes e benchmark nunca chamam uma versão
 * diretamente: sempre passam pelo descritor, então adicionar uma versão nova
 * não muda nenhum harness.
 *
 * Regras da API (valem para todas as implementações):
 *   - chave de 32 bytes, tag de 16 bytes;
 *   - IV de `ivlen` bytes, lido de um buffer de 16 bytes (SNOW-V-GCM usa 16;
 *     os baselines OpenSSL usam os 12 primeiros);
 *   - chamada única por pacote, sem contexto: em SNOW-V-GCM H depende de
 *     chave e IV, então não há o que reaproveitar entre pacotes;
 *   - nenhum alinhamento exigido em nenhum buffer;
 *   - in-place permitido somente com ponteiros idênticos (ct == pt);
 *     sobreposição parcial é indefinida;
 *   - aad/pt/ct podem ser NULL quando o comprimento correspondente é 0;
 *   - encrypt devolve 0 em caso de sucesso, outro valor em erro interno;
 *   - decrypt devolve 0 se a tag confere, -1 caso contrário; na falha os
 *     `len` bytes de `pt` são zerados (permite decifração em passada única);
 *   - a tag é comparada em tempo constante;
 *   - len e aadlen < 2^31 (os baselines OpenSSL convertem para int).
 */
#ifndef SNOWV_GCM_H
#define SNOWV_GCM_H

#include <stddef.h>
#include <stdint.h>

#define AEAD_KEY_BYTES 32
#define AEAD_IV_BYTES  16   /* tamanho do buffer de IV; ver aead_impl.ivlen */
#define AEAD_TAG_BYTES 16

/* Recursos de CPU (bits de aead_impl.features e de cpu_features()). */
enum {
    FEAT_AESNI   = 1u << 0,
    FEAT_PCLMUL  = 1u << 1,
    FEAT_AVX2    = 1u << 2,
    FEAT_VAES    = 1u << 3,
    FEAT_VPCLMUL = 1u << 4,
};

typedef enum {
    IMPL_SNOWV,     /* versões do projeto: v0, v1, v2, v3 */
    IMPL_BASELINE,  /* OpenSSL: AES-256-GCM, ChaCha20-Poly1305 */
    IMPL_MUTANT,    /* implementações erradas de propósito (support/mutants.c) */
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

/*
 * Keystream bruto da cifra no modo puro (sem autenticação), usado pelo KAT
 * do SNOW-V (Listing 2 do artigo) e pela coluna "SNOW-V" do benchmark.
 * O modo AEAD inicializa diferente (seção 4, eq. 12: b7..b0 recebem
 * constantes em vez de zero), então este hook NÃO dá o keystream do GCM.
 */
typedef void (*keystream_fn)(const uint8_t key[AEAD_KEY_BYTES],
                             const uint8_t iv[AEAD_IV_BYTES],
                             uint8_t *out, size_t len);

/*
 * GHASH isolado: out = GHASH_H(aad || pad || ct || pad || len(aad) || len(ct)),
 * com a convenção de bytes/bits do NIST SP 800-38D. Na v3, que funde
 * keystream e GHASH, o hook expõe as mesmas peças (potências, grupos de
 * 256 bits, resto) sem o keystream; o laço fundido em si só é coberto pelo
 * kat e pelo diff.
 * No SNOW-V-GCM (seção 4 e Apêndice D do artigo): H = z(0), máscara da tag
 * = z(1), z(2).. cifram o texto; tag = GHASH_H(A, C) xor z(1). Conferido
 * contra os 6 vetores do Listing 3 com um GHASH NIST independente.
 */
typedef void (*ghash_fn)(const uint8_t h[16],
                         const uint8_t *aad, size_t aadlen,
                         const uint8_t *ct, size_t ctlen,
                         uint8_t out[16]);

typedef struct aead_impl {
    const char     *name;       /* ex.: "v0", "ossl-aes256gcm" */
    const char     *desc;       /* uma linha, aparece em --list */
    impl_kind       kind;
    unsigned        features;   /* FEAT_* exigidos; harness pula se ausentes */
    size_t          ivlen;      /* bytes de IV realmente usados (16 ou 12) */
    aead_encrypt_fn encrypt;
    aead_decrypt_fn decrypt;
    keystream_fn    keystream;  /* NULL se não se aplica */
    ghash_fn        ghash;      /* NULL se não exposto */
} aead_impl;

/* src/registry.c: tabelas terminadas em NULL. */
extern const aead_impl *const aead_versions[];   /* IMPL_SNOWV */
extern const aead_impl *const aead_baselines[];  /* IMPL_BASELINE */

/* src/cpu.c: recursos presentes nesta máquina (inclui checagem de XSAVE/YMM). */
unsigned cpu_features(void);

/* 1 se a máquina tem todos os recursos exigidos por `impl`. */
int impl_supported(const aead_impl *impl);

#endif
