/*
 * difftest — teste diferencial: compara implementações contra uma referência
 * (por padrão v0) com entradas aleatórias, determinísticas dada a semente.
 *
 *   difftest [--ref NOME] [--impl NOME]... [--iters N] [--seed S]
 *            [--maxlen L] [--list] [--selftest] [-v]
 *
 * Por iteração: ct/tag iguais à referência, decifração cruzada nos dois
 * sentidos, adulteração (bit em ct, tag, aad) rejeitada com saída zerada,
 * in-place igual a out-of-place, buffers desalinhados com canários em volta
 * de toda saída, e keystream igual quando os dois expõem o hook.
 *
 * Saída: 0 passou, 1 falhou, 2 erro de uso, 77 nada a comparar (SKIP).
 * --selftest: as próprias baselines passam contra si mesmas e cada mutante
 * de mutant_kinds[] é reprovado.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "impls.h"
#include "snowv_gcm.h"
#include "util.h"

#define AAD_MAX   1024
#define GUARD     64    /* canários depois de cada região de saída */
#define MAXOFF    64    /* deslocamento em [0, MAXOFF) */
#define FILLBYTE  0xa5  /* saída de decrypt pré-preenchida (prova o zeramento) */

static const size_t edges[] = {
    0, 1, 2, 15, 16, 17, 31, 32, 33, 47, 48, 49, 63, 64, 65, 95, 96, 97,
    127, 128, 129, 255, 256, 257, 511, 512, 513, 1023, 1024, 1025,
    2047, 2048, 2049, 4095, 4096, 4097, 16383, 16384, 16385,
};
#define NEDGES (sizeof edges / sizeof edges[0])

/* ---- contexto da falha ---- */

static struct {
    const char *ref, *impl;
    uint64_t seed;
    long iter;
    size_t len, aadlen;
    int quiet;   /* selftest: uma linha só */
} ctx;

static void report(const char *check)
{
    if (ctx.quiet) {
        printf("    detectado: %s (iter %ld, len %zu, aadlen %zu)\n",
               check, ctx.iter, ctx.len, ctx.aadlen);
        return;
    }
    fprintf(stderr, "\nFALHA: %s\n  impl %s, ref %s\n  SEED=0x%016" PRIx64
            " iteração %ld, len %zu, aadlen %zu\n",
            check, ctx.impl, ctx.ref, ctx.seed, ctx.iter, ctx.len, ctx.aadlen);
}

/* hex_diff imprime o buffer inteiro; aqui só uma janela em volta do 1º erro. */
static void show_diff(const char *label, const uint8_t *got, const uint8_t *want,
                      size_t len)
{
    if (ctx.quiet)
        return;
    size_t i = 0;
    while (i < len && got[i] == want[i])
        i++;
    size_t start = i >= 32 ? (i - 32) & ~(size_t)15 : 0;
    size_t n = len - start < 96 ? len - start : 96;
    fprintf(stderr, "  %s: janela [%zu, %zu) de %zu bytes\n", label, start,
            start + n, len);
    hex_diff(stderr, label, got + start, want + start, n);
}

/* 0 se iguais; senão reporta e devolve 1. */
static int cmp(const char *check, const uint8_t *got, const uint8_t *want, size_t len)
{
    if (len == 0 || memcmp(got, want, len) == 0)
        return 0;
    report(check);
    show_diff(check, got, want, len);
    return 1;
}

static int expect_rc(const char *check, int got, int want)
{
    if (got == want)
        return 0;
    report(check);
    if (!ctx.quiet)
        fprintf(stderr, "  retorno %d, esperado %d\n", got, want);
    return 1;
}

/* ---- buffers desalinhados com canários ---- */

typedef struct {
    uint8_t *base;
    size_t cap;
    uint8_t *p;     /* início dos dados, base + off */
    size_t len;
} cbuf;

static uint8_t canary(size_t i) { return (uint8_t)(0x3c ^ (i * 29)); }

static void cb_init(cbuf *b, size_t maxlen)
{
    b->cap = MAXOFF + maxlen + GUARD;
    if (!(b->base = malloc(b->cap))) {
        perror("malloc");
        exit(2);
    }
}

/* Escolhe deslocamento, pinta canários antes e depois; dados ficam com `fill`. */
static uint8_t *cb_place(cbuf *b, rng_t *r, size_t len, int fill)
{
    size_t off = rng_below(r, MAXOFF);
    b->p = b->base + off;
    b->len = len;
    for (size_t i = 0; i < off; i++)
        b->base[i] = canary(i);
    memset(b->p, fill, len);
    for (size_t i = off + len; i < off + len + GUARD; i++)
        b->base[i] = canary(i);
    return b->p;
}

/* Copia src para uma posição desalinhada. */
static uint8_t *cb_load(cbuf *b, rng_t *r, const uint8_t *src, size_t len)
{
    uint8_t *p = cb_place(b, r, len, 0);
    if (len)
        memcpy(p, src, len);
    return p;
}

static int cb_check(const cbuf *b, const char *what)
{
    size_t off = (size_t)(b->p - b->base), end = off + b->len;
    for (size_t i = 0; i < end + GUARD; i++) {
        if (i == off)
            i = end;   /* pula os dados */
        if (i < end + GUARD && b->base[i] != canary(i)) {
            char msg[128];
            long pos = (long)i - (long)off;
            snprintf(msg, sizeof msg, "canário alterado em %s (byte %ld relativo à saída de %zu B)",
                     what, pos, b->len);
            report(msg);
            return 1;
        }
    }
    return 0;
}

/* ---- geração de entradas ---- */

static size_t pick_len(rng_t *r, size_t max)
{
    if (rng_below(r, 2) == 0) {
        size_t k = rng_below(r, NEDGES + 1);
        size_t v = k == NEDGES ? max : edges[k];
        return v > max ? max : v;
    }
    return rng_below(r, max + 1);
}

static size_t pick_aadlen(rng_t *r, size_t max)
{
    switch (rng_below(r, 4)) {
    case 0:  return 0;
    case 1:
    case 2:  return pick_len(r, max);
    default: return max ? 1 + rng_below(r, max) : 0;
    }
}

static int is_zero(const uint8_t *p, size_t len)
{
    uint8_t acc = 0;
    for (size_t i = 0; i < len; i++)
        acc |= p[i];
    return acc == 0;
}

/* ---- comparação de um par ---- */

typedef struct {
    uint8_t *aad, *pt, *ct_r, *pt_r, *tmp, *ks_r;
    cbuf in_aad, in_pt, in_ct, out_ct, out_pt, out_tag, inplace, ks;
} bufs;

static void bufs_init(bufs *B, size_t maxlen)
{
    size_t n = maxlen ? maxlen : 1;
    if (!(B->aad = malloc(AAD_MAX)) || !(B->pt = malloc(n)) || !(B->ct_r = malloc(n)) ||
        !(B->pt_r = malloc(n)) || !(B->tmp = malloc(n > AAD_MAX ? n : AAD_MAX)) ||
        !(B->ks_r = malloc(n))) {
        perror("malloc");
        exit(2);
    }
    cb_init(&B->in_aad, AAD_MAX);
    cb_init(&B->in_pt, maxlen);
    cb_init(&B->in_ct, maxlen);
    cb_init(&B->out_ct, maxlen);
    cb_init(&B->out_pt, maxlen);
    cb_init(&B->out_tag, AEAD_TAG_BYTES);
    cb_init(&B->inplace, maxlen);
    cb_init(&B->ks, maxlen);
}

static void bufs_free(bufs *B)
{
    free(B->aad); free(B->pt); free(B->ct_r); free(B->pt_r); free(B->tmp); free(B->ks_r);
    free(B->in_aad.base); free(B->in_pt.base); free(B->in_ct.base); free(B->out_ct.base);
    free(B->out_pt.base); free(B->out_tag.base); free(B->inplace.base); free(B->ks.base);
}

/* NULL quando len == 0 em metade das vezes (permitido pelo contrato). */
static const uint8_t *maybe_null(rng_t *r, const uint8_t *p, size_t len)
{
    return (len == 0 && rng_below(r, 2)) ? NULL : p;
}

/* Decifra com entrada adulterada: deve devolver -1 e zerar a saída. */
static int tamper_dec(const aead_impl *I, bufs *B, rng_t *r, const char *what,
                      const uint8_t key[32], const uint8_t iv[16],
                      const uint8_t *aad, size_t aadlen, const uint8_t *ct, size_t len,
                      const uint8_t tag[16])
{
    char msg[96];
    uint8_t *out = cb_place(&B->out_pt, r, len, FILLBYTE);
    int rc = I->decrypt(key, iv, aad, aadlen, ct, len, tag, out);
    snprintf(msg, sizeof msg, "%s adulterado aceito por decrypt", what);
    if (expect_rc(msg, rc, -1))
        return 1;
    if (!is_zero(out, len)) {
        snprintf(msg, sizeof msg, "%s adulterado: saída de decrypt não zerada", what);
        report(msg);
        memset(B->tmp, 0, len);
        show_diff("pt", out, B->tmp, len);
        return 1;
    }
    snprintf(msg, sizeof msg, "decrypt (%s adulterado)", what);
    return cb_check(&B->out_pt, msg);
}

static int one_iter(const aead_impl *R, const aead_impl *I, bufs *B, rng_t *r,
                    size_t maxlen)
{
    uint8_t key[AEAD_KEY_BYTES], iv[AEAD_IV_BYTES], tag_r[16], tagx[16];
    size_t len = pick_len(r, maxlen);
    size_t aadlen = pick_aadlen(r, maxlen < AAD_MAX ? maxlen : AAD_MAX);
    ctx.len = len;
    ctx.aadlen = aadlen;

    rng_bytes(r, key, sizeof key);
    rng_bytes(r, iv, sizeof iv);
    rng_bytes(r, B->aad, aadlen);
    rng_bytes(r, B->pt, len);

    /* referência, buffers alinhados */
    if (expect_rc("encrypt da ref", R->encrypt(key, iv, maybe_null(r, B->aad, aadlen), aadlen,
                                               maybe_null(r, B->pt, len), len,
                                               len ? B->ct_r : NULL, tag_r), 0))
        return 1;

    /* impl, entradas e saídas desalinhadas */
    const uint8_t *aad = maybe_null(r, cb_load(&B->in_aad, r, B->aad, aadlen), aadlen);
    const uint8_t *pt = maybe_null(r, cb_load(&B->in_pt, r, B->pt, len), len);
    uint8_t *ct = cb_place(&B->out_ct, r, len, 0);
    uint8_t *tag = cb_place(&B->out_tag, r, 16, 0);
    if (expect_rc("encrypt da impl", I->encrypt(key, iv, aad, aadlen, pt, len,
                                                len ? ct : NULL, tag), 0) ||
        cb_check(&B->out_ct, "ct do encrypt") || cb_check(&B->out_tag, "tag do encrypt") ||
        cmp("encrypt alterou o aad de entrada", B->in_aad.p, B->aad, aadlen) ||
        cmp("encrypt alterou o pt de entrada", B->in_pt.p, B->pt, len) ||
        cmp("ct difere da ref", ct, B->ct_r, len) ||
        cmp("tag difere da ref", tag, tag_r, 16))
        return 1;

    /* impl decifra a saída da ref */
    const uint8_t *ctin = cb_load(&B->in_ct, r, B->ct_r, len);
    uint8_t *out = cb_place(&B->out_pt, r, len, FILLBYTE);
    if (expect_rc("impl rejeitou saída da ref", I->decrypt(key, iv, aad, aadlen, ctin, len,
                                                          tag_r, out), 0) ||
        cb_check(&B->out_pt, "pt do decrypt") ||
        cmp("decrypt alterou o ct de entrada", B->in_ct.p, B->ct_r, len) ||
        cmp("pt do decrypt da impl difere", out, B->pt, len))
        return 1;

    /* ref decifra a saída da impl */
    memcpy(B->tmp, ct, len);
    memcpy(tagx, tag, 16);
    memset(B->pt_r, FILLBYTE, len);
    if (expect_rc("ref rejeitou saída da impl", R->decrypt(key, iv, B->aad, aadlen, B->tmp, len,
                                                          tagx, B->pt_r), 0) ||
        cmp("pt do decrypt da ref difere", B->pt_r, B->pt, len))
        return 1;

    /* adulteração: sempre sobre cópias */
    if (len) {
        memcpy(B->tmp, B->ct_r, len);
        B->tmp[rng_below(r, len)] ^= (uint8_t)(1u << rng_below(r, 8));
        if (tamper_dec(I, B, r, "ct", key, iv, aad, aadlen, B->tmp, len, tag_r))
            return 1;
    }
    memcpy(tagx, tag_r, 16);
    tagx[rng_below(r, 16)] ^= (uint8_t)(1u << rng_below(r, 8));
    if (tamper_dec(I, B, r, "tag", key, iv, aad, aadlen, ctin, len, tagx))
        return 1;
    if (aadlen) {
        memcpy(B->tmp, B->aad, aadlen);
        B->tmp[rng_below(r, aadlen)] ^= (uint8_t)(1u << rng_below(r, 8));
        if (tamper_dec(I, B, r, "aad", key, iv, B->tmp, aadlen, ctin, len, tag_r))
            return 1;
    }

    /* in-place */
    if (len) {
        uint8_t *io = cb_load(&B->inplace, r, B->pt, len);
        uint8_t *tg = cb_place(&B->out_tag, r, 16, 0);
        if (expect_rc("encrypt in-place", I->encrypt(key, iv, aad, aadlen, io, len, io, tg), 0) ||
            cb_check(&B->inplace, "ct in-place") || cb_check(&B->out_tag, "tag in-place") ||
            cmp("ct in-place difere", io, B->ct_r, len) ||
            cmp("tag in-place difere", tg, tag_r, 16))
            return 1;
        memcpy(tagx, tg, 16);
        if (expect_rc("decrypt in-place", I->decrypt(key, iv, aad, aadlen, io, len, tagx, io), 0) ||
            cb_check(&B->inplace, "pt in-place") ||
            cmp("pt in-place difere", io, B->pt, len))
            return 1;
    }

    /* keystream */
    if (R->keystream && I->keystream) {
        size_t klen = pick_len(r, maxlen);
        ctx.len = klen;
        ctx.aadlen = 0;
        R->keystream(key, iv, B->ks_r, klen);
        uint8_t *ks = cb_place(&B->ks, r, klen, 0);
        I->keystream(key, iv, ks, klen);
        if (cb_check(&B->ks, "keystream") || cmp("keystream difere", ks, B->ks_r, klen))
            return 1;
    }
    return 0;
}

/* 0 passou, 1 falhou. */
static int run_pair(const aead_impl *R, const aead_impl *I, uint64_t seed, long iters,
                    size_t maxlen, int verbose)
{
    bufs B;
    int fail = 0;
    bufs_init(&B, maxlen);
    ctx.ref = R->name;
    ctx.impl = I->name;
    ctx.seed = seed;
    for (long it = 0; it < iters && !fail; it++) {
        rng_t r;
        rng_seed(&r, seed + (uint64_t)it * 0x9e3779b97f4a7c15ULL);
        ctx.iter = it;
        fail = one_iter(R, I, &B, &r, maxlen);
        if (verbose && !fail && (it + 1) % 1000 == 0)
            fprintf(stderr, "  %s: %ld iterações\n", I->name, it + 1);
    }
    bufs_free(&B);
    return fail;
}

/* ---- selftest ---- */

/*
 * Mutantes locais para as checagens que mutant_kinds[] não cobre:
 * escrita além do fim da saída (store vetorial de 32 B) e decrypt que não
 * zera a saída na falha.
 */
static const aead_impl *local_base;
static aead_impl mut_overrun, mut_nozero;

static int overrun_enc(const uint8_t key[32], const uint8_t iv[16], const uint8_t *aad,
                       size_t aadlen, const uint8_t *pt, size_t len, uint8_t *ct,
                       uint8_t tag[16])
{
    int r = local_base->encrypt(key, iv, aad, aadlen, pt, len, ct, tag);
    if (len % 32)
        ct[len | 31] ^= 0x01;   /* toca o último byte do bloco de 32 B, além do fim */
    return r;
}

static int nozero_dec(const uint8_t key[32], const uint8_t iv[16], const uint8_t *aad,
                      size_t aadlen, const uint8_t *ct, size_t len, const uint8_t tag[16],
                      uint8_t *pt)
{
    int r = local_base->decrypt(key, iv, aad, aadlen, ct, len, tag, pt);
    if (r && len)
        memset(pt, 0x01, len);
    return r;
}

static int expect_local(const aead_impl *R, aead_impl *m, const char *name, uint64_t seed,
                        long iters, size_t maxlen)
{
    ctx.quiet = 1;
    int pass = run_pair(R, m, seed, iters, maxlen, 0) == 0;
    ctx.quiet = 0;
    printf("%s  %-22s vs %-30s esperado reprovar, obtido %s\n", pass ? "FAIL" : "PASS",
           R->name, name, pass ? "passou" : "reprovado");
    fflush(stdout);
    return pass;
}

static int expect(const char *ref, const char *impl, int want_pass, uint64_t seed,
                  long iters, size_t maxlen)
{
    const aead_impl *R = impl_find(ref), *I = impl_find(impl);
    if (!R || !I) {
        printf("FAIL  %s vs %s: não encontrada\n", ref, impl);
        return 1;
    }
    if (!want_pass)
        ctx.quiet = 1;
    int pass = run_pair(R, I, seed, iters, maxlen, 0) == 0;
    ctx.quiet = 0;
    int ok = pass == want_pass;
    printf("%s  %-22s vs %-30s esperado %s, obtido %s\n", ok ? "PASS" : "FAIL", ref, impl,
           want_pass ? "passar" : "reprovar", pass ? "passou" : "reprovado");
    fflush(stdout);
    return !ok;
}

static int selftest(uint64_t seed, long iters, size_t maxlen)
{
    const char *aes = "ossl-aes256gcm", *cc = "ossl-chacha20poly1305";
    char name[96];
    int bad = 0;
    printf("difftest selftest: SEED=0x%016" PRIx64 ", %ld iterações, maxlen %zu\n",
           seed, iters, maxlen);
    bad += expect(aes, aes, 1, seed, iters, maxlen);
    bad += expect(cc, cc, 1, seed, iters, maxlen);
    for (const char *const *k = mutant_kinds; *k; k++) {
        snprintf(name, sizeof name, "mut-%s:%s", *k, aes);
        bad += expect(aes, name, 0, seed, iters, maxlen);
    }
    if ((local_base = impl_find(aes))) {
        mut_overrun = mut_nozero = *local_base;
        mut_overrun.name = "local-overrun";
        mut_overrun.encrypt = overrun_enc;
        mut_nozero.name = "local-nozero";
        mut_nozero.decrypt = nozero_dec;
        bad += expect_local(local_base, &mut_overrun, mut_overrun.name, seed, iters, maxlen);
        bad += expect_local(local_base, &mut_nozero, mut_nozero.name, seed, iters, maxlen);
    } else {
        printf("FAIL  %s não encontrada\n", aes);
        bad++;
    }
    printf("difftest selftest: %s (%d expectativa(s) violada(s))\n", bad ? "FALHOU" : "OK", bad);
    return bad ? 1 : 0;
}

/* ---- main ---- */

static void usage(void)
{
    fprintf(stderr,
            "uso: difftest [--ref NOME] [--impl NOME]... [--iters N] [--seed S]\n"
            "              [--maxlen L] [--list] [--selftest] [-v]\n");
    exit(2);
}

int main(int argc, char **argv)
{
    const char *refname = "v0";
    const char *impls[64];
    int nimpl = 0, verbose = 0, do_self = 0, iters_set = 0;
    long iters = 10000;
    size_t maxlen = 16384 + 64;
    uint64_t seed = seed_from_env();

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int more = i + 1 < argc;
        if (!strcmp(a, "--ref") && more)
            refname = argv[++i];
        else if (!strcmp(a, "--impl") && more) {
            if (nimpl == 64)
                usage();
            impls[nimpl++] = argv[++i];
        } else if (!strcmp(a, "--iters") && more) {
            iters = strtol(argv[++i], NULL, 0);
            iters_set = 1;
        } else if (!strcmp(a, "--seed") && more)
            seed = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(a, "--maxlen") && more)
            maxlen = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(a, "--list")) {
            impl_list(stdout);
            return 0;
        } else if (!strcmp(a, "--selftest"))
            do_self = 1;
        else if (!strcmp(a, "-v"))
            verbose = 1;
        else
            usage();
    }
    if (iters < 0)
        usage();

    if (do_self)
        return selftest(seed, iters_set ? iters : 1000, maxlen);

    const aead_impl *R = impl_find(refname);
    if (!R) {
        printf("SKIP: referência '%s' não registrada\n", refname);
        return 77;
    }
    if (!impl_supported(R)) {
        printf("SKIP: referência '%s' sem suporte nesta CPU\n", refname);
        return 77;
    }

    /* padrão: todas as outras versões registradas */
    if (nimpl == 0)
        for (const aead_impl *const *t = aead_versions; *t && nimpl < 64; t++)
            if (strcmp((*t)->name, R->name) != 0)
                impls[nimpl++] = (*t)->name;

    printf("difftest: ref %s, SEED=0x%016" PRIx64 ", %ld iterações, maxlen %zu\n",
           R->name, seed, iters, maxlen);
    fflush(stdout);

    int ran = 0;
    for (int k = 0; k < nimpl; k++) {
        const aead_impl *I = impl_find(impls[k]);
        if (!I) {
            fprintf(stderr, "erro: implementação '%s' não existe (veja --list)\n", impls[k]);
            return 2;
        }
        if (I->ivlen != R->ivlen) {
            fprintf(stderr, "erro: ivlen de %s (%zu) difere da ref %s (%zu)\n", I->name,
                    I->ivlen, R->name, R->ivlen);
            return 2;
        }
        if (!impl_supported(I)) {
            printf("  %s: pulada (sem suporte nesta CPU)\n", I->name);
            continue;
        }
        if (run_pair(R, I, seed, iters, maxlen, verbose)) {
            printf("FAIL  %s vs %s (reproduza com SEED=0x%016" PRIx64 ")\n", I->name, R->name,
                   seed);
            return 1;
        }
        printf("PASS  %s vs %s\n", I->name, R->name);
        fflush(stdout);
        ran++;
    }
    if (!ran) {
        printf("SKIP: nenhuma implementação para comparar com %s\n", R->name);
        return 77;
    }
    return 0;
}
