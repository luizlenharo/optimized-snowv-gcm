/*
 * kat — vetores conhecidos (Apêndice C do artigo do SNOW-V) contra cada
 * implementação registrada.
 *
 *   kat [--impl NOME]... [--file ARQ]... [--list] [--list-mutants] [-v]
 *       [--count] [--dump]
 *
 * Padrões: todas as versões de aead_versions[] e
 * tests/vectors/snowv_appendix_c.txt.
 *
 * Por registro aead × implementação: cifra (ct e tag), decifra (0 e pt),
 * cifra e decifra in-place, e decifra com tag/ct/aad adulterados (deve
 * devolver -1 e zerar pt). Por registro keystream: compara impl->keystream
 * (SKIP se o hook for NULL). Registro aead com h e mask e implementação com
 * hook ghash: confere ghash(h, aad, ct) XOR mask == tag.
 *
 * --count: só carrega os arquivos e imprime "aead=N keystream=M hmask=K".
 * --dump:  só carrega e imprime cada registro em hex canônico (para
 *          tests/kat/check_appendix_c.py conferir a transcrição).
 *
 * Saída: 0 tudo passou; 1 alguma falha, erro de arquivo, ou nenhum vetor
 * carregado; 77 nada a testar (nenhuma versão registrada/suportada, ou
 * todos os testes pulados).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "impls.h"
#include "snowv_gcm.h"
#include "util.h"
#include "vecfile.h"

#define DEFAULT_FILE "tests/vectors/snowv_appendix_c.txt"
#define MAX_DETAIL   20     /* falhas detalhadas por implementação sem -v */
#define DIFF_WIN     64     /* bytes mostrados por hex_diff em buffers longos */
#define IV_PAD       0xa5   /* bytes do buffer de IV além de ivlen */
#define OUT_FILL     0x5a   /* lixo pré-carregado nas saídas */

static int verbose;
static int detail_left;   /* falhas ainda detalhadas nesta implementação */
static int suppressed;    /* falhas não detalhadas */

typedef struct {
    const aead_impl *im;
    const vec_t     *v;
    int              fails;
} ctx_t;

/* Buffer de `n` bytes desalinhado (endereço ímpar) e terminando exatamente no
 * fim da alocação; NULL se n == 0 (a API aceita NULL com comprimento 0). */
typedef struct { uint8_t *base, *p; } buf_t;

static buf_t buf_new(size_t n, int fill)
{
    buf_t b = { NULL, NULL };
    if (!n)
        return b;
    if (!(b.base = malloc(n + 1))) {
        perror("malloc");
        exit(1);
    }
    b.p = b.base + 1;
    memset(b.p, fill, n);
    return b;
}

static void buf_free(buf_t *b) { free(b->base); b->base = b->p = NULL; }

/* Conta a falha; 1 se ela foi impressa (cabe no limite de detalhes). */
static int fail(ctx_t *c, const char *what)
{
    c->fails++;
    if (!verbose && detail_left <= 0) {
        suppressed++;
        return 0;
    }
    detail_left--;
    printf("FAIL %s %s (%s): %s\n", c->im->name, c->v->where,
           c->v->name[0] ? c->v->name : "-", what);
    return 1;
}

/* Compara e, na diferença, mostra uma janela com hex_diff. */
static void cmp(ctx_t *c, const char *what, const uint8_t *got, const uint8_t *want,
                size_t n)
{
    if (!n || memcmp(got, want, n) == 0)
        return;
    if (!fail(c, what))
        return;
    size_t i = 0;
    while (got[i] == want[i])
        i++;
    size_t off = n <= DIFF_WIN ? 0 : (i / 16) * 16, w = n - off < DIFF_WIN ? n - off : DIFF_WIN;
    if (off || w < n)
        printf("  (%zu bytes; primeiro diferente em %zu; janela %zu..%zu)\n",
               n, i, off, off + w - 1);
    hex_diff(stdout, what, got + off, want + off, w);
}

static void expect_rc(ctx_t *c, const char *what, int got, int want)
{
    if (got == want)
        return;
    char m[160];
    snprintf(m, sizeof m, "%s devolveu %d, esperado %d", what, got, want);
    fail(c, m);
}

static void expect_zero(ctx_t *c, const char *what, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (p[i]) {
            char m[160];
            snprintf(m, sizeof m, "%s: pt não zerado na falha (byte %zu = %02x)", what, i, p[i]);
            fail(c, m);
            return;
        }
}

/* Decifra com uma adulteração e exige rejeição com pt zerado. */
static void tamper_check(ctx_t *c, const uint8_t key[32], const uint8_t iv[16],
                         const char *what, const uint8_t *aad, size_t aadlen,
                         const uint8_t *ct, const uint8_t tag[16])
{
    const vec_t *v = c->v;
    buf_t out = buf_new(v->len, OUT_FILL);
    int r = c->im->decrypt(key, iv, aad, aadlen, ct, v->len, tag, out.p);
    expect_rc(c, what, r, -1);
    expect_zero(c, what, out.p, v->len);
    buf_free(&out);
}

static void run_aead(ctx_t *c)
{
    const aead_impl *im = c->im;
    const vec_t *v = c->v;
    uint8_t iv[AEAD_IV_BYTES], tag[AEAD_TAG_BYTES];

    if (v->ivlen != im->ivlen) {
        char m[200];
        snprintf(m, sizeof m, "iv do vetor tem %zu bytes (linha %d), mas %s usa ivlen = %zu",
                 v->ivlen, v->iv_line, im->name, im->ivlen);
        fail(c, m);
        return;
    }
    /* Bytes além de ivlen recebem lixo: a implementação deve ignorá-los. */
    memset(iv, IV_PAD, sizeof iv);
    memcpy(iv, v->iv, v->ivlen);

    buf_t aad = buf_new(v->aadlen, 0), pt = buf_new(v->len, 0);
    if (v->aadlen)
        memcpy(aad.p, v->aad, v->aadlen);
    if (v->len)
        memcpy(pt.p, v->pt, v->len);

    /* cifra */
    buf_t ct = buf_new(v->len, OUT_FILL);
    memset(tag, OUT_FILL, sizeof tag);
    expect_rc(c, "encrypt", im->encrypt(v->key, iv, aad.p, v->aadlen, pt.p, v->len, ct.p, tag), 0);
    cmp(c, "encrypt ct", ct.p, v->ct, v->len);
    cmp(c, "encrypt tag", tag, v->tag, AEAD_TAG_BYTES);
    buf_free(&ct);

    /* decifra (usa ct e tag do vetor, não os recém-calculados) */
    buf_t ctv = buf_new(v->len, 0), out = buf_new(v->len, OUT_FILL);
    if (v->len)
        memcpy(ctv.p, v->ct, v->len);
    expect_rc(c, "decrypt", im->decrypt(v->key, iv, aad.p, v->aadlen, ctv.p, v->len, v->tag, out.p), 0);
    cmp(c, "decrypt pt", out.p, v->pt, v->len);
    buf_free(&out);

    /* in-place (ct == pt) */
    buf_t io = buf_new(v->len, 0);
    if (v->len)
        memcpy(io.p, v->pt, v->len);
    memset(tag, OUT_FILL, sizeof tag);
    expect_rc(c, "encrypt in-place", im->encrypt(v->key, iv, aad.p, v->aadlen, io.p, v->len, io.p, tag), 0);
    cmp(c, "encrypt in-place ct", io.p, v->ct, v->len);
    cmp(c, "encrypt in-place tag", tag, v->tag, AEAD_TAG_BYTES);
    if (v->len)
        memcpy(io.p, v->ct, v->len);
    expect_rc(c, "decrypt in-place", im->decrypt(v->key, iv, aad.p, v->aadlen, io.p, v->len, v->tag, io.p), 0);
    cmp(c, "decrypt in-place pt", io.p, v->pt, v->len);
    buf_free(&io);

    /* GHASH isolado, se o vetor traz h/mask e a implementação expõe o hook */
    if (v->has_hm && im->ghash) {
        uint8_t g[16];
        im->ghash(v->h, aad.p, v->aadlen, ctv.p, v->len, g);
        for (int i = 0; i < 16; i++)
            g[i] ^= v->mask[i];
        cmp(c, "ghash(h, aad, ct) ^ mask", g, v->tag, 16);
    }

    /* adulterações: um bit na tag, no ct e no aad */
    uint8_t badtag[AEAD_TAG_BYTES];
    memcpy(badtag, v->tag, sizeof badtag);
    badtag[0] ^= 0x01;
    tamper_check(c, v->key, iv, "decrypt tag adulterada", aad.p, v->aadlen, ctv.p, badtag);
    if (v->len) {
        ctv.p[v->len / 2] ^= 0x80;
        tamper_check(c, v->key, iv, "decrypt ct adulterado", aad.p, v->aadlen, ctv.p, v->tag);
        ctv.p[v->len / 2] ^= 0x80;
    }
    if (v->aadlen) {
        aad.p[v->aadlen - 1] ^= 0x01;
        tamper_check(c, v->key, iv, "decrypt aad adulterado", aad.p, v->aadlen, ctv.p, v->tag);
    }

    buf_free(&ctv);
    buf_free(&aad);
    buf_free(&pt);
}

/* 1 se executou, 0 se pulou (hook ausente). */
static int run_keystream(ctx_t *c)
{
    const vec_t *v = c->v;
    if (!c->im->keystream)
        return 0;
    buf_t out = buf_new(v->kslen, OUT_FILL);
    c->im->keystream(v->key, v->iv, out.p, v->kslen);
    cmp(c, "keystream", out.p, v->ks, v->kslen);
    buf_free(&out);
    return 1;
}

static void dump_hex(const char *field, const uint8_t *b, size_t n)
{
    printf("%s ", field);
    for (size_t i = 0; i < n; i++)
        printf("%02x", b[i]);
    putchar('\n');
}

static void dump(const vec_list *vl)
{
    for (size_t i = 0; i < vl->n; i++) {
        const vec_t *v = &vl->v[i];
        printf("rec %s %s\n", v->type == VEC_AEAD ? "aead" : "keystream", v->name);
        dump_hex("key", v->key, AEAD_KEY_BYTES);
        dump_hex("iv", v->iv, v->ivlen);
        if (v->type == VEC_KEYSTREAM) {
            dump_hex("ks", v->ks, v->kslen);
            continue;
        }
        dump_hex("aad", v->aad, v->aadlen);
        dump_hex("pt", v->pt, v->len);
        dump_hex("ct", v->ct, v->len);
        dump_hex("tag", v->tag, AEAD_TAG_BYTES);
        if (v->has_hm) {
            dump_hex("h", v->h, 16);
            dump_hex("mask", v->mask, 16);
        }
    }
}

static void usage(FILE *f)
{
    fprintf(f, "uso: kat [--impl NOME]... [--file ARQ]... [--list] [--list-mutants] [-v]\n"
               "         [--count] [--dump]\n"
               "  padrões: todas as versões registradas; " DEFAULT_FILE "\n");
}

int main(int argc, char **argv)
{
    const char *impl_names[64], *files[64];
    int nimpl = 0, nfile = 0, list = 0, list_mut = 0, count = 0, dodump = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if ((!strcmp(a, "--impl") || !strcmp(a, "--file")) && i + 1 < argc) {
            int is_impl = a[2] == 'i';
            if ((is_impl ? nimpl : nfile) == 64) {
                fprintf(stderr, "kat: argumentos demais\n");
                return 1;
            }
            if (is_impl)
                impl_names[nimpl++] = argv[++i];
            else
                files[nfile++] = argv[++i];
        } else if (!strcmp(a, "--list")) {
            list = 1;
        } else if (!strcmp(a, "--list-mutants")) {
            list_mut = 1;
        } else if (!strcmp(a, "--count")) {
            count = 1;
        } else if (!strcmp(a, "--dump")) {
            dodump = 1;
        } else if (!strcmp(a, "-v")) {
            verbose = 1;
        } else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout);
            return 0;
        } else {
            fprintf(stderr, "kat: argumento inválido: %s\n", a);
            usage(stderr);
            return 1;
        }
    }

    if (list_mut) {   /* para o selftest iterar mutant_kinds[] */
        for (const char *const *k = mutant_kinds; *k; k++)
            puts(*k);
        return 0;
    }

    if (!nfile)
        files[nfile++] = DEFAULT_FILE;

    vec_list vl = { 0 };
    int load_err = 0;
    for (int i = 0; i < nfile; i++) {
        size_t before = vl.n;
        if (vec_load(files[i], &vl) != 0)
            load_err = 1;
        else if (verbose)
            printf("%s: %zu registro(s)\n", files[i], vl.n - before);
    }
    if (load_err) {
        fprintf(stderr, "kat: erro nos arquivos de vetores\n");
        vec_free(&vl);
        return 1;
    }

    if (count || dodump) {
        if (dodump)
            dump(&vl);
        if (count) {
            size_t na = 0, nk = 0, nh = 0;
            for (size_t i = 0; i < vl.n; i++) {
                na += vl.v[i].type == VEC_AEAD;
                nk += vl.v[i].type == VEC_KEYSTREAM;
                nh += vl.v[i].has_hm;
            }
            printf("aead=%zu keystream=%zu hmask=%zu\n", na, nk, nh);
        }
        vec_free(&vl);
        return 0;
    }

    if (list) {
        impl_list(stdout);
        printf("vetores (%zu):\n", vl.n);
        for (size_t i = 0; i < vl.n; i++) {
            const vec_t *v = &vl.v[i];
            if (v->type == VEC_AEAD)
                printf("  %-40s aead      iv=%zu aad=%zu pt=%zu  %s\n", v->where,
                       v->ivlen, v->aadlen, v->len, v->name);
            else
                printf("  %-40s keystream iv=%zu ks=%zu  %s\n", v->where,
                       v->ivlen, v->kslen, v->name);
        }
        vec_free(&vl);
        return 0;
    }

    /* implementações a testar */
    const aead_impl *impls[64];
    int n = 0, unsupported = 0;
    if (nimpl) {
        for (int i = 0; i < nimpl; i++) {
            const aead_impl *im = impl_find(impl_names[i]);
            if (!im) {
                fprintf(stderr, "kat: implementação desconhecida: %s (ver --list)\n",
                        impl_names[i]);
                vec_free(&vl);
                return 1;
            }
            if (!impl_supported(im)) {
                printf("SKIP %s: sem suporte nesta CPU\n", im->name);
                unsupported++;
                continue;
            }
            impls[n++] = im;
        }
    } else {
        for (const aead_impl *const *p = aead_versions; *p && n < 64; p++) {
            if (!impl_supported(*p)) {
                printf("SKIP %s: sem suporte nesta CPU\n", (*p)->name);
                unsupported++;
                continue;
            }
            impls[n++] = *p;
        }
    }
    if (!n) {
        printf(unsupported ? "SKIP: nenhuma implementação suportada nesta CPU\n"
                           : "SKIP: nenhuma versão registrada\n");
        vec_free(&vl);
        return 77;
    }
    /* KAT vazio nunca passa. */
    if (!vl.n) {
        fprintf(stderr, "kat: nenhum vetor carregado\n");
        vec_free(&vl);
        return 1;
    }

    int total_fail = 0, total_run = 0, total_skip = 0;
    for (int k = 0; k < n; k++) {
        int ok = 0, bad = 0, skip = 0;
        detail_left = MAX_DETAIL;
        suppressed = 0;
        for (size_t i = 0; i < vl.n; i++) {
            ctx_t c = { impls[k], &vl.v[i], 0 };
            if (vl.v[i].type == VEC_AEAD) {
                run_aead(&c);
            } else if (!run_keystream(&c)) {
                skip++;
                printf("SKIP %s %s (%s): keystream não exposto\n", c.im->name,
                       c.v->where, c.v->name[0] ? c.v->name : "-");
                continue;
            }
            if (c.fails)
                bad++;
            else
                ok++;
            if (verbose && !c.fails)
                printf("ok   %s %s (%s)\n", c.im->name, c.v->where,
                       c.v->name[0] ? c.v->name : "-");
        }
        if (suppressed)
            printf("  ... %d falha(s) sem detalhe (use -v)\n", suppressed);
        printf("%s %s: %d ok, %d falha(s), %d pulado(s) de %zu vetor(es)\n",
               bad ? "FAIL" : (ok ? "OK  " : "SKIP"), impls[k]->name, ok, bad, skip, vl.n);
        total_fail += bad;
        total_run += ok + bad;
        total_skip += skip;
    }
    vec_free(&vl);

    if (total_fail)
        return 1;
    if (!total_run) {
        printf("SKIP: nenhum teste executado (%d pulado(s))\n", total_skip);
        return 77;
    }
    return 0;
}
