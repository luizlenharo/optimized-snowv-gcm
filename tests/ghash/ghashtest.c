#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/evp.h>

#include "ghash_ref.h"
#include "paper_vec.h"
#include "snowv_gcm.h"
#include "util.h"

#define LEN_MAX 1100

static const ghash_fn oracle = ghash_ref;

static int verbose;

static const size_t edges[] = {
    0, 1, 2, 15, 16, 17, 31, 32, 33, 47, 48, 49, 63, 64, 65, 95, 96, 97,
    127, 128, 129, 255, 256, 257, 511, 512, 513, 1023, 1024, 1025,
};
#define NEDGES (sizeof edges / sizeof edges[0])

static size_t pick_len(rng_t *r)
{
    if (rng_below(r, 2) == 0)
        return edges[rng_below(r, NEDGES)];
    return rng_below(r, LEN_MAX + 1);
}

static size_t pick_aadlen(rng_t *r)
{
    return rng_below(r, 4) == 0 ? 0 : pick_len(r);
}

static void die(const char *msg)
{
    fprintf(stderr, "error: %s\n", msg);
    exit(2);
}

static EVP_CIPHER_CTX *gcm_ctx, *ecb_ctx;

static void ossl_gcm(const uint8_t key[32], const uint8_t iv[12], const uint8_t *a, size_t al,
                     const uint8_t *p, size_t pl, uint8_t *c, uint8_t tag[16])
{
    int outl;
    if (EVP_EncryptInit_ex(gcm_ctx, EVP_aes_256_gcm(), NULL, key, iv) != 1 ||
        (al && EVP_EncryptUpdate(gcm_ctx, NULL, &outl, a, (int)al) != 1) ||
        (pl && EVP_EncryptUpdate(gcm_ctx, c, &outl, p, (int)pl) != 1) ||
        EVP_EncryptFinal_ex(gcm_ctx, c + pl, &outl) != 1 ||
        EVP_CIPHER_CTX_ctrl(gcm_ctx, EVP_CTRL_AEAD_GET_TAG, 16, tag) != 1)
        die("OpenSSL AES-256-GCM failed");
}

static void ossl_ecb(const uint8_t key[32], const uint8_t *in, uint8_t *out, int n)
{
    int outl;
    if (EVP_EncryptInit_ex(ecb_ctx, EVP_aes_256_ecb(), NULL, key, NULL) != 1 ||
        EVP_CIPHER_CTX_set_padding(ecb_ctx, 0) != 1 ||
        EVP_EncryptUpdate(ecb_ctx, out, &outl, in, n) != 1 || outl != n)
        die("OpenSSL AES-256-ECB failed");
}

enum { V_R87, V_NOLEN, V_LENBYTES, V_NOPAD, V_SWAPLEN, V_LELEN };

static void mul_wrong_r(const uint8_t x[16], const uint8_t y[16], uint8_t z[16])
{
    uint8_t Z[16] = { 0 }, V[16];
    memcpy(V, y, 16);
    for (int i = 0; i < 128; i++) {
        if ((x[i / 8] >> (7 - i % 8)) & 1)
            for (int j = 0; j < 16; j++)
                Z[j] ^= V[j];
        int lsb = V[15] & 1;
        for (int j = 15; j > 0; j--)
            V[j] = (uint8_t)((V[j] >> 1) | (V[j - 1] << 7));
        V[0] >>= 1;
        if (lsb)
            V[15] ^= 0x87;
    }
    memcpy(z, Z, 16);
}

static void mut_absorb(int kind, uint8_t Y[16], const uint8_t X[16], const uint8_t H[16])
{
    for (int j = 0; j < 16; j++)
        Y[j] ^= X[j];
    if (kind == V_R87)
        mul_wrong_r(Y, H, Y);
    else
        gf128_mul_ref(Y, H, Y);
}

static void mut_absorb_padded(int kind, uint8_t Y[16], const uint8_t *b, size_t n,
                              const uint8_t H[16])
{
    for (size_t off = 0; off < n; off += 16) {
        uint8_t X[16] = { 0 };
        memcpy(X, b + off, n - off < 16 ? n - off : 16);
        mut_absorb(kind, Y, X, H);
    }
}

static void put64(uint8_t *p, uint64_t v, int little)
{
    for (int j = 0; j < 8; j++)
        p[little ? j : 7 - j] = (uint8_t)(v >> (8 * j));
}

static void ghash_mut(int kind, const uint8_t h[16], const uint8_t *a, size_t al,
                      const uint8_t *c, size_t cl, uint8_t out[16])
{
    uint8_t Y[16] = { 0 }, L[16];
    if (kind == V_NOPAD) {
        uint8_t *cat = malloc(al + cl + 1);
        if (!cat)
            die("malloc");
        if (al)
            memcpy(cat, a, al);
        if (cl)
            memcpy(cat + al, c, cl);
        mut_absorb_padded(kind, Y, cat, al + cl, h);
        free(cat);
    } else {
        mut_absorb_padded(kind, Y, a, al, h);
        mut_absorb_padded(kind, Y, c, cl, h);
    }
    if (kind != V_NOLEN) {
        uint64_t s = kind == V_LENBYTES ? 1 : 8;
        uint64_t l1 = (kind == V_SWAPLEN ? cl : al) * s, l2 = (kind == V_SWAPLEN ? al : cl) * s;
        put64(L, l1, kind == V_LELEN);
        put64(L + 8, l2, kind == V_LELEN);
        mut_absorb(kind, Y, L, h);
    }
    memcpy(out, Y, 16);
}

#define VARIANT(fn, k) \
    static void fn(const uint8_t h[16], const uint8_t *a, size_t al, \
                   const uint8_t *c, size_t cl, uint8_t out[16]) \
    { ghash_mut(k, h, a, al, c, cl, out); }
VARIANT(v_r87, V_R87)
VARIANT(v_nolen, V_NOLEN)
VARIANT(v_lenbytes, V_LENBYTES)
VARIANT(v_nopad, V_NOPAD)
VARIANT(v_swaplen, V_SWAPLEN)
VARIANT(v_lelen, V_LELEN)

static const struct { const char *name; ghash_fn fn; } variants[] = {
    { "wrong R (0x87 in byte 15)",           v_r87 },
    { "no length block",                     v_nolen },
    { "lengths in bytes, not bits",          v_lenbytes },
    { "no zero padding of partial block",    v_nopad },
    { "len(C) || len(A) swapped",            v_swaplen },
    { "little-endian lengths",               v_lelen },
};
#define NVARIANTS (sizeof variants / sizeof variants[0])

static long check_ossl(ghash_fn f, uint64_t seed, long iters, int loud)
{
    uint8_t *a = malloc(LEN_MAX + 1), *p = malloc(LEN_MAX + 1), *c = malloc(LEN_MAX + 1);
    long bad = -1;
    if (!a || !p || !c)
        die("malloc");
    for (long it = 0; it < iters && bad < 0; it++) {
        rng_t r;
        uint8_t key[32], blk[32] = { 0 }, ek[32], tag[16], s[16], g[16];
        rng_seed(&r, seed + (uint64_t)it * 0x9e3779b97f4a7c15ULL);
        size_t al = pick_aadlen(&r), pl = pick_len(&r);
        rng_bytes(&r, key, 32);
        rng_bytes(&r, blk + 16, 12);
        rng_bytes(&r, a, al);
        rng_bytes(&r, p, pl);

        ossl_gcm(key, blk + 16, a, al, p, pl, c, tag);
        blk[31] = 1;
        ossl_ecb(key, blk, ek, 32);
        for (int j = 0; j < 16; j++)
            s[j] = tag[j] ^ ek[16 + j];

        f(ek, al ? a : NULL, al, pl ? c : NULL, pl, g);
        if (memcmp(g, s, 16) != 0) {
            bad = it;
            if (loud) {
                fprintf(stderr, "  SEED=0x%016" PRIx64 " iteration %ld, aadlen %zu, ctlen %zu\n",
                        seed, it, al, pl);
                hex_print(stderr, "  H   ", ek, 16);
                hex_diff(stderr, "  GHASH vs tag^E(J0)", g, s, 16);
            }
        }
    }
    free(a); free(p); free(c);
    return bad;
}

static long check_hook(ghash_fn f, uint64_t seed, long iters, int loud)
{
    uint8_t *a = malloc(LEN_MAX + 64), *c = malloc(LEN_MAX + 64);
    long bad = -1;
    if (!a || !c)
        die("malloc");
    for (long it = 0; it < iters && bad < 0; it++) {
        rng_t r;
        uint8_t h[16], want[16], got[16];
        rng_seed(&r, seed + (uint64_t)it * 0x9e3779b97f4a7c15ULL);
        size_t al = pick_aadlen(&r), cl = pick_len(&r);
        uint8_t *ap = a + rng_below(&r, 64), *cp = c + rng_below(&r, 64);
        rng_bytes(&r, h, 16);
        rng_bytes(&r, ap, al);
        rng_bytes(&r, cp, cl);
        oracle(h, al ? ap : NULL, al, cl ? cp : NULL, cl, want);
        f(h, al ? ap : NULL, al, cl ? cp : NULL, cl, got);
        if (memcmp(got, want, 16) != 0) {
            bad = it;
            if (loud) {
                fprintf(stderr, "  SEED=0x%016" PRIx64 " iteration %ld, aadlen %zu, ctlen %zu\n",
                        seed, it, al, cl);
                hex_print(stderr, "  H", h, 16);
                hex_diff(stderr, "  hook vs ghash_ref", got, want, 16);
            }
        }
    }
    free(a); free(c);
    return bad;
}

static int step2(uint64_t seed, long iters)
{
    long bad = check_ossl(oracle, seed, iters, 1);
    if (bad < 0)
        printf("PASS  step 2: ghash_ref == OpenSSL tag XOR E_K(J0) (%ld iterations)\n", iters);
    else
        printf("FAIL  step 2: ghash_ref diverges from OpenSSL at iteration %ld\n", bad);
    return bad >= 0;
}

static int step3(uint64_t seed, long iters)
{
    const aead_impl *const *tabs[] = { aead_versions, aead_baselines };
    int n = 0, fails = 0;
    for (size_t t = 0; t < 2; t++)
        for (const aead_impl *const *p = tabs[t]; *p; p++) {
            const aead_impl *I = *p;
            if (!I->ghash)
                continue;
            n++;
            if (!impl_supported(I)) {
                printf("      step 3: %s skipped (not supported on this CPU)\n", I->name);
                continue;
            }
            long bad = check_hook(I->ghash, seed, iters, 1);
            if (bad < 0)
                printf("PASS  step 3: ghash hook of %s == ghash_ref (%ld iterations)\n",
                       I->name, iters);
            else
                printf("FAIL  step 3: ghash hook of %s diverges at iteration %ld\n", I->name, bad);
            fails += bad >= 0;
        }
    if (!n)
        printf("      step 3: no ghash hook registered\n");
    return fails;
}

static int step4(uint64_t seed, long iters)
{
    int fails = 0;
    long b0 = check_hook(oracle, seed, iters, 1);
    printf("%s  step 4: step 3 accepts ghash_ref against itself\n", b0 < 0 ? "PASS" : "FAIL");
    fails += b0 >= 0;
    for (size_t k = 0; k < NVARIANTS; k++) {
        long b2 = check_ossl(variants[k].fn, seed, iters, 0);
        long b3 = check_hook(variants[k].fn, seed, iters, 0);
        int ok2 = b2 >= 0, ok3 = b3 >= 0;
        if (ok2)
            printf("PASS  step 4: step 2 rejects '%s' (iteration %ld)\n", variants[k].name, b2);
        else
            printf("FAIL  step 4: step 2 does NOT reject '%s'\n", variants[k].name);
        if (ok3)
            printf("PASS  step 4: step 3 rejects '%s' (iteration %ld)\n", variants[k].name, b3);
        else
            printf("FAIL  step 4: step 3 does NOT reject '%s'\n", variants[k].name);
        fails += !ok2 + !ok3;
    }
    return fails;
}

static int paper_one(void *arg, const paper_vec *v)
{
    uint8_t g[16];
    int *bad = arg;
    oracle(v->h, v->aadlen ? v->aad : NULL, v->aadlen, v->ctlen ? v->ct : NULL, v->ctlen, g);
    for (int j = 0; j < 16; j++)
        g[j] ^= v->mask[j];
    if (memcmp(g, v->tag, 16) != 0) {
        fprintf(stderr, "  line %d (%s), aadlen %zu, ctlen %zu\n", v->line, v->name,
                v->aadlen, v->ctlen);
        hex_diff(stderr, "  GHASH^mask vs tag", g, v->tag, 16);
        (*bad)++;
    } else if (verbose) {
        printf("      paper: %s ok\n", v->name);
    }
    return 0;
}

static int step_paper(const char *path)
{
    int bad = 0;
    long n = paper_vec_each(path, paper_one, &bad);
    if (n == -1) {
        printf("SKIP  paper: %s not found\n", path);
        return 0;
    }
    if (n == -2) {
        printf("FAIL  paper: format error in %s\n", path);
        return 1;
    }
    if (n == 0) {
        printf("SKIP  paper: no aead record with h and mask in %s\n", path);
        return 0;
    }
    if (bad)
        printf("FAIL  paper: %d of %ld vector(s) with ghash_ref(h, aad, ct) ^ mask != tag\n",
               bad, n);
    else
        printf("PASS  paper: ghash_ref(h, aad, ct) ^ mask == tag in %ld vector(s) of %s\n",
               n, path);
    return bad != 0;
}

static void usage(void)
{
    fprintf(stderr, "usage: ghashtest [--iters N] [--seed S] [--vectors FILE] [--selftest] [-v]\n");
    exit(2);
}

int main(int argc, char **argv)
{
    long iters = 4000;
    int self = 0;
    const char *vectors = "tests/vectors/snowv_appendix_c.txt";
    uint64_t seed = seed_from_env();

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int more = i + 1 < argc;
        if (!strcmp(a, "--iters") && more)
            iters = strtol(argv[++i], NULL, 0);
        else if (!strcmp(a, "--seed") && more)
            seed = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(a, "--vectors") && more)
            vectors = argv[++i];
        else if (!strcmp(a, "--selftest"))
            self = 1;
        else if (!strcmp(a, "-v"))
            verbose = 1;
        else
            usage();
    }
    if (iters <= 0)
        usage();
    if (!(gcm_ctx = EVP_CIPHER_CTX_new()) || !(ecb_ctx = EVP_CIPHER_CTX_new()))
        die("EVP_CIPHER_CTX_new");

    printf("ghashtest%s: SEED=0x%016" PRIx64 ", %ld iterations\n", self ? " selftest" : "",
           seed, iters);
    fflush(stdout);
    int fails = step2(seed, iters);
    if (self)
        fails += step4(seed, iters);
    else
        fails += step3(seed, iters) + step_paper(vectors);
    if (verbose || self)
        printf("ghashtest%s: %s (%d failure(s))\n", self ? " selftest" : "",
               fails ? "FAILED" : "OK", fails);

    EVP_CIPHER_CTX_free(gcm_ctx);
    EVP_CIPHER_CTX_free(ecb_ctx);
    return fails ? 1 : 0;
}
