/*
 * Leitor mínimo dos registros `type = aead` dos arquivos em tests/vectors/, só com o
 * que o ghashtest precisa: h, mask, aad, ct, tag. Independente do leitor do
 * kat (tests/kat/vecfile.c) de propósito; demais campos são ignorados.
 *
 * Formato: `#` até o fim da linha é comentário (linha só de comentário é
 * ignorada); registros separados por linhas em branco; `campo = hex`; linha
 * que começa com espaço/tab continua o campo anterior.
 */
#ifndef PAPER_VEC_H
#define PAPER_VEC_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *name;   /* campo name (pode ser "") */
    int line;           /* linha onde o registro começa */
    uint8_t h[16], mask[16], tag[16];
    const uint8_t *aad, *ct;
    size_t aadlen, ctlen;
} paper_vec;

/*
 * Chama cb para cada registro aead que tem h e mask. cb devolve 0 para
 * continuar. Devolve o número de registros entregues, -1 se o arquivo não
 * abre, -2 em erro de formato (mensagem em stderr com arquivo:linha) ou se
 * algum cb devolveu != 0.
 */
long paper_vec_each(const char *path, int (*cb)(void *arg, const paper_vec *v), void *arg);

#endif
