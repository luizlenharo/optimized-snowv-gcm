/* Leitor de arquivos de vetores; formato descrito em vecfile.h. */
#define _GNU_SOURCE
#include "vecfile.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ghash/ghash_ref.h"
#include "util.h"

enum { F_TYPE, F_NAME, F_KEY, F_IV, F_AAD, F_PT, F_CT, F_TAG, F_KS, F_H, F_MASK, F_N };

static const char *const fnames[F_N] = {
    "type", "name", "key", "iv", "aad", "pt", "ct", "tag", "ks", "h", "mask",
};

/* Campos permitidos por tipo (bits 1 << F_*). */
#define BIT(f) (1u << (f))
static const unsigned allowed_aead = BIT(F_TYPE) | BIT(F_NAME) | BIT(F_KEY) | BIT(F_IV) |
                                     BIT(F_AAD) | BIT(F_PT) | BIT(F_CT) | BIT(F_TAG) |
                                     BIT(F_H) | BIT(F_MASK);
static const unsigned allowed_ks   = BIT(F_TYPE) | BIT(F_NAME) | BIT(F_KEY) | BIT(F_IV) | BIT(F_KS);

typedef struct {
    char  *txt;
    size_t len, cap;
    int    line;   /* linha onde o campo começou; 0 = ausente */
} rawf;

typedef struct {
    rawf f[F_N];
    int  start;    /* linha da primeira linha do registro; 0 = nenhum aberto */
    int  cur;      /* último campo visto (para continuação), -1 se nenhum */
} rawrec;

static const char *g_path;

static void err(int line, const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "%s:%d: erro: ", g_path, line);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) {
        perror("realloc");
        exit(1);
    }
    return q;
}

static void raw_append(rawf *r, const char *s, size_t n)
{
    if (r->len + n + 2 > r->cap) {
        r->cap = (r->len + n + 2) * 2;
        r->txt = xrealloc(r->txt, r->cap);
    }
    if (r->len)
        r->txt[r->len++] = ' ';
    memcpy(r->txt + r->len, s, n);
    r->len += n;
    r->txt[r->len] = '\0';
}

static void rec_reset(rawrec *rec)
{
    for (int i = 0; i < F_N; i++) {
        rec->f[i].len = 0;
        rec->f[i].line = 0;
        if (rec->f[i].txt)
            rec->f[i].txt[0] = '\0';
    }
    rec->start = 0;
    rec->cur = -1;
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s))
        s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1]))
        *--e = '\0';
    return s;
}

/* Decodifica o campo; *out = NULL se vazio. -1 em hex inválido. */
static int decode(const rawf *r, int fi, uint8_t **out, size_t *n)
{
    *out = NULL;
    *n = 0;
    if (!r->line || !r->len)
        return 0;
    uint8_t *buf = xrealloc(NULL, r->len / 2 + 1);
    long k = hex_decode(r->txt, buf, r->len / 2 + 1);
    if (k < 0) {
        err(r->line, "hex inválido no campo '%s'", fnames[fi]);
        free(buf);
        return -1;
    }
    if (k == 0) {
        free(buf);
        return 0;
    }
    *out = buf;
    *n = (size_t)k;
    return 0;
}

/* Decodifica para um buffer fixo exigindo tamanho em [lo, hi]. */
static int decode_fixed(const rawf *r, int fi, uint8_t *dst, size_t lo, size_t hi,
                        size_t *got)
{
    uint8_t *tmp;
    size_t n;
    if (decode(r, fi, &tmp, &n) != 0)
        return -1;
    if (n < lo || n > hi) {
        if (lo == hi)
            err(r->line, "campo '%s' com %zu bytes; esperado %zu", fnames[fi], n, lo);
        else
            err(r->line, "campo '%s' com %zu bytes; esperado de %zu a %zu",
                fnames[fi], n, lo, hi);
        free(tmp);
        return -1;
    }
    if (n)
        memcpy(dst, tmp, n);
    free(tmp);
    if (got)
        *got = n;
    return 0;
}

/* Fecha o registro aberto: valida e acrescenta a `out`. */
static int rec_finish(rawrec *rec, vec_list *out)
{
    rawf *f = rec->f;
    vec_t v;
    memset(&v, 0, sizeof v);

    if (!f[F_TYPE].line) {
        err(rec->start, "registro sem campo 'type'");
        return -1;
    }
    unsigned allowed;
    if (strcmp(f[F_TYPE].txt, "aead") == 0) {
        v.type = VEC_AEAD;
        allowed = allowed_aead;
    } else if (strcmp(f[F_TYPE].txt, "keystream") == 0) {
        v.type = VEC_KEYSTREAM;
        allowed = allowed_ks;
    } else {
        err(f[F_TYPE].line, "type '%s' desconhecido (aead ou keystream)", f[F_TYPE].txt);
        return -1;
    }
    for (int i = 0; i < F_N; i++)
        if (f[i].line && !(allowed & BIT(i))) {
            err(f[i].line, "campo '%s' não pertence a registro %s", fnames[i], f[F_TYPE].txt);
            return -1;
        }
    static const int req_common[] = { F_KEY, F_IV };
    for (size_t i = 0; i < sizeof req_common / sizeof *req_common; i++)
        if (!f[req_common[i]].line) {
            err(rec->start, "registro sem campo '%s'", fnames[req_common[i]]);
            return -1;
        }
    int req = v.type == VEC_AEAD ? F_TAG : F_KS;
    if (!f[req].line) {
        err(rec->start, "registro sem campo '%s'", fnames[req]);
        return -1;
    }

    snprintf(v.name, sizeof v.name, "%s", f[F_NAME].line ? f[F_NAME].txt : "");
    snprintf(v.where, sizeof v.where, "%s:%d", g_path, rec->start);
    v.iv_line = f[F_IV].line;

    if (decode_fixed(&f[F_KEY], F_KEY, v.key, AEAD_KEY_BYTES, AEAD_KEY_BYTES, NULL) != 0)
        return -1;
    /* keystream usa sempre o buffer de IV inteiro; aead confere com cada ivlen. */
    size_t ivlo = v.type == VEC_KEYSTREAM ? AEAD_IV_BYTES : 1;
    if (decode_fixed(&f[F_IV], F_IV, v.iv, ivlo, AEAD_IV_BYTES, &v.ivlen) != 0)
        return -1;

    if (v.type == VEC_KEYSTREAM) {
        if (decode(&f[F_KS], F_KS, &v.ks, &v.kslen) != 0)
            return -1;
        if (!v.kslen) {
            err(f[F_KS].line, "campo 'ks' vazio");
            return -1;
        }
    } else {
        size_t ctlen;
        if (decode_fixed(&f[F_TAG], F_TAG, v.tag, AEAD_TAG_BYTES, AEAD_TAG_BYTES, NULL) != 0)
            goto fail;
        if (decode(&f[F_AAD], F_AAD, &v.aad, &v.aadlen) != 0 ||
            decode(&f[F_PT], F_PT, &v.pt, &v.len) != 0 ||
            decode(&f[F_CT], F_CT, &v.ct, &ctlen) != 0)
            goto fail;
        if (ctlen != v.len) {
            err(f[F_CT].line ? f[F_CT].line : rec->start,
                "ct com %zu bytes, mas pt tem %zu", ctlen, v.len);
            goto fail;
        }
        if (!f[F_H].line != !f[F_MASK].line) {
            int fi = f[F_H].line ? F_H : F_MASK;
            err(f[fi].line, "campo '%s' sem '%s' (h e mask vêm juntos)",
                fnames[fi], fnames[fi == F_H ? F_MASK : F_H]);
            goto fail;
        }
        if (f[F_H].line) {
            uint8_t g[16];
            if (decode_fixed(&f[F_H], F_H, v.h, 16, 16, NULL) != 0 ||
                decode_fixed(&f[F_MASK], F_MASK, v.mask, 16, 16, NULL) != 0)
                goto fail;
            ghash_ref(v.h, v.aad, v.aadlen, v.ct, v.len, g);
            for (int i = 0; i < 16; i++)
                g[i] ^= v.mask[i];
            if (memcmp(g, v.tag, 16) != 0) {
                err(f[F_TAG].line, "GHASH_h(aad, ct) XOR mask não confere com tag "
                    "(erro de transcrição em h, mask, tag, aad ou ct?)");
                goto fail;
            }
            v.has_hm = 1;
        }
    }

    if (out->n == out->cap) {
        out->cap = out->cap ? out->cap * 2 : 64;
        out->v = xrealloc(out->v, out->cap * sizeof *out->v);
    }
    out->v[out->n++] = v;
    return 0;

fail:
    free(v.aad);
    free(v.pt);
    free(v.ct);
    return -1;
}

static void vec_clear(vec_t *v)
{
    free(v->aad);
    free(v->pt);
    free(v->ct);
    free(v->ks);
}

int vec_load(const char *path, vec_list *out)
{
    FILE *fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "%s: %s\n", path, strerror(errno));
        return -1;
    }
    g_path = path;

    size_t n0 = out->n;
    rawrec rec;
    memset(&rec, 0, sizeof rec);
    rec_reset(&rec);

    char *line = NULL;
    size_t cap = 0;
    int lineno = 0, rc = 0;

    for (;;) {
        ssize_t got = getline(&line, &cap, fp);
        if (got < 0)
            break;
        lineno++;
        line[strcspn(line, "\r\n")] = '\0';
        char *hash = strchr(line, '#');
        if (hash)
            *hash = '\0';

        const char *p = line;
        while (isspace((unsigned char)*p))
            p++;
        if (!*p) {
            if (hash)            /* linha só de comentário: ignora */
                continue;
            if (rec.start) {     /* linha em branco: fecha o registro */
                if (rec_finish(&rec, out) != 0) {
                    rc = -1;
                    break;
                }
                rec_reset(&rec);
            }
            continue;
        }

        if (isspace((unsigned char)line[0])) {   /* continuação */
            if (rec.cur < 0) {
                err(lineno, "linha de continuação sem campo anterior");
                rc = -1;
                break;
            }
            if (rec.cur == F_TYPE || rec.cur == F_NAME) {
                err(lineno, "campo '%s' não aceita continuação", fnames[rec.cur]);
                rc = -1;
                break;
            }
            char *s = trim(line);
            raw_append(&rec.f[rec.cur], s, strlen(s));
            continue;
        }

        char *eq = strchr(line, '=');
        if (!eq) {
            err(lineno, "esperado 'campo = valor'");
            rc = -1;
            break;
        }
        *eq = '\0';
        char *key = trim(line), *val = trim(eq + 1);
        int fi;
        for (fi = 0; fi < F_N; fi++)
            if (strcmp(key, fnames[fi]) == 0)
                break;
        if (fi == F_N) {
            err(lineno, "campo desconhecido '%s'", key);
            rc = -1;
            break;
        }
        if (!rec.start)
            rec.start = lineno;
        if (rec.f[fi].line) {
            err(lineno, "campo '%s' repetido (primeiro na linha %d)", key, rec.f[fi].line);
            rc = -1;
            break;
        }
        rec.f[fi].line = lineno;
        rec.cur = fi;
        raw_append(&rec.f[fi], val, strlen(val));   /* vazio garante txt != NULL */
    }
    if (rc == 0 && ferror(fp)) {
        fprintf(stderr, "%s: erro de leitura\n", path);
        rc = -1;
    }
    if (rc == 0 && rec.start && rec_finish(&rec, out) != 0)
        rc = -1;

    free(line);
    for (int i = 0; i < F_N; i++)
        free(rec.f[i].txt);
    fclose(fp);

    if (rc != 0) {   /* desfaz o que este arquivo acrescentou */
        while (out->n > n0)
            vec_clear(&out->v[--out->n]);
    }
    return rc;
}

void vec_free(vec_list *l)
{
    for (size_t i = 0; i < l->n; i++)
        vec_clear(&l->v[i]);
    free(l->v);
    l->v = NULL;
    l->n = l->cap = 0;
}
