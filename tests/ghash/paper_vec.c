/* Leitor mínimo de registros aead (h, mask, aad, ct, tag). Ver paper_vec.h. */
#include "paper_vec.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

enum { F_H, F_MASK, F_AAD, F_CT, F_TAG, F_TYPE, F_NAME, NF };
static const char *const fname[NF] = { "h", "mask", "aad", "ct", "tag", "type", "name" };

typedef struct {
    char *txt[NF];   /* texto acumulado de cada campo; NULL = ausente */
    int line;        /* 0 = nenhum campo ainda */
} rec;

static void rec_clear(rec *r)
{
    for (int i = 0; i < NF; i++) {
        free(r->txt[i]);
        r->txt[i] = NULL;
    }
    r->line = 0;
}

static int append(char **dst, const char *s)
{
    size_t a = *dst ? strlen(*dst) : 0, b = strlen(s);
    char *p = realloc(*dst, a + b + 2);
    if (!p)
        return -1;
    if (a)
        p[a++] = ' ';
    memcpy(p + a, s, b + 1);
    *dst = p;
    return 0;
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s))
        s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1]))
        s[--n] = '\0';
    return s;
}

/* Decodifica campo hex; want > 0 exige exatamente want bytes. */
static long decode(const char *path, const rec *r, int f, uint8_t *out, size_t max, long want)
{
    long n = r->txt[f] ? hex_decode(r->txt[f], out, max) : 0;
    if (n < 0 || (want > 0 && n != want)) {
        fprintf(stderr, "%s:%d: campo %s inválido (hex ruim ou tamanho != %ld)\n", path,
                r->line, fname[f], want);
        return -1;
    }
    return n;
}

/* 0 ignorado/entregue, -2 erro. */
static int finish(const char *path, rec *r, int (*cb)(void *, const paper_vec *), void *arg,
                  long *count)
{
    int rc = 0;
    if (!r->line || !r->txt[F_TYPE] || strcmp(r->txt[F_TYPE], "aead") != 0 ||
        !r->txt[F_H] || !r->txt[F_MASK])
        goto out;

    size_t cap = (r->txt[F_AAD] ? strlen(r->txt[F_AAD]) : 0) +
                 (r->txt[F_CT] ? strlen(r->txt[F_CT]) : 0) + 1;
    uint8_t *aad = malloc(cap), *ct = malloc(cap);
    paper_vec v = { .name = r->txt[F_NAME] ? r->txt[F_NAME] : "", .line = r->line };
    long al, cl;
    if (!aad || !ct || decode(path, r, F_H, v.h, 16, 16) < 0 ||
        decode(path, r, F_MASK, v.mask, 16, 16) < 0 ||
        decode(path, r, F_TAG, v.tag, 16, 16) < 0 ||
        (al = decode(path, r, F_AAD, aad, cap, 0)) < 0 ||
        (cl = decode(path, r, F_CT, ct, cap, 0)) < 0) {
        rc = -2;
    } else {
        v.aad = aad;
        v.aadlen = (size_t)al;
        v.ct = ct;
        v.ctlen = (size_t)cl;
        if (cb(arg, &v) != 0)
            rc = -2;
        (*count)++;
    }
    free(aad);
    free(ct);
out:
    rec_clear(r);
    return rc;
}

long paper_vec_each(const char *path, int (*cb)(void *arg, const paper_vec *v), void *arg)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;

    rec r = { { NULL }, 0 };
    char *buf = NULL;
    size_t bcap = 0;
    long count = 0, err = 0;
    int lineno = 0, cur = -1;   /* cur: campo da última linha `k = v` (-1 = ignorado) */

    while (!err && getline(&buf, &bcap, f) >= 0) {
        lineno++;
        char *s = buf;
        while (*s == ' ' || *s == '\t')
            s++;
        if (*s == '#')
            continue;                       /* linha só de comentário */
        int cont = s != buf;
        char *hash = strchr(s, '#');
        if (hash)
            *hash = '\0';
        s = trim(s);
        if (!*s) {                          /* linha em branco: fim de registro */
            err = finish(path, &r, cb, arg, &count);
            cur = -1;
            continue;
        }
        if (cont) {                         /* continuação do campo anterior */
            if (!r.line) {
                fprintf(stderr, "%s:%d: continuação fora de registro\n", path, lineno);
                err = -2;
            } else if (cur >= 0 && append(&r.txt[cur], s) < 0) {
                err = -2;
            }
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) {
            fprintf(stderr, "%s:%d: esperado `campo = valor`\n", path, lineno);
            err = -2;
            continue;
        }
        *eq = '\0';
        char *k = trim(s), *val = trim(eq + 1);
        if (!r.line)
            r.line = lineno;
        cur = -1;
        for (int i = 0; i < NF; i++)
            if (strcmp(k, fname[i]) == 0)
                cur = i;
        if (cur >= 0) {
            if (r.txt[cur]) {
                fprintf(stderr, "%s:%d: campo %s repetido\n", path, lineno, k);
                err = -2;
            } else if (append(&r.txt[cur], val) < 0) {
                err = -2;
            }
        }
    }
    if (!err)
        err = finish(path, &r, cb, arg, &count);
    rec_clear(&r);
    free(buf);
    fclose(f);
    return err ? -2 : count;
}
