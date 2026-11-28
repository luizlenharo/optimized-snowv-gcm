/*
 * Leitor de arquivos de vetores conhecidos (formato em tests/vectors/).
 *
 * Formato:
 *   - `#` até o fim da linha é comentário; linha só de comentário é ignorada;
 *   - registros separados por linha em branco;
 *   - cada linha é `campo = valor`; linha que começa com espaço/tab continua
 *     o hex do campo anterior (PDFs quebram hex longo); hex pode ter espaços;
 *   - campos: type (aead|keystream), name (texto livre), key, iv, aad, pt,
 *     ct, tag, ks, h, mask. aad/pt/ct ausentes = vazios; h (chave do GHASH)
 *     e mask (máscara da tag) são opcionais em aead, mas vêm juntos.
 *
 * Validação estrita na carga (erro com arquivo:linha): campo desconhecido ou
 * repetido, hex inválido, key != 32 bytes, tag != 16, ct != pt em tamanho,
 * campo que não pertence ao tipo, keystream com iv != 16 bytes, h/mask
 * != 16 bytes ou um sem o outro, e GHASH_H(aad, ct) XOR mask != tag
 * (GHASH de referência; pega erro de transcrição do vetor).
 * O iv de registros aead pode ter de 1 a 16 bytes; a igualdade com o ivlen
 * de cada implementação é checada em tempo de execução (kat.c).
 */
#ifndef KAT_VECFILE_H
#define KAT_VECFILE_H

#include <stddef.h>
#include <stdint.h>

#include "snowv_gcm.h"

typedef enum { VEC_AEAD, VEC_KEYSTREAM } vec_type;

typedef struct {
    vec_type type;
    char     name[128];
    char     where[300];               /* "arquivo:linha" do início do registro */
    int      iv_line;                  /* linha do campo iv (para erros de ivlen) */
    uint8_t  key[AEAD_KEY_BYTES];
    uint8_t  iv[AEAD_IV_BYTES];
    size_t   ivlen;
    uint8_t *aad, *pt, *ct, *ks;       /* NULL quando o comprimento é 0 */
    size_t   aadlen, len, kslen;       /* len = |pt| = |ct| */
    uint8_t  tag[AEAD_TAG_BYTES];
    int      has_hm;                   /* 1 se h e mask presentes */
    uint8_t  h[16], mask[16];
} vec_t;

typedef struct {
    vec_t *v;
    size_t n, cap;
} vec_list;

/* Acrescenta os registros de `path` a `out`. 0 se ok; -1 em erro (já impresso
 * em stderr; nenhum registro do arquivo é acrescentado). */
int vec_load(const char *path, vec_list *out);

void vec_free(vec_list *l);

#endif
