/*
 * breakdown — custo fixo por pacote, decomposto (objetivo 5 da proposta).
 *
 * O build/bench mede pacotes de 1 byte para cima e não separa as partes do
 * custo fixo. Aqui medimos, em ciclos de núcleo (mesma PMU do bench):
 *
 *   seal0        encrypt de mensagem vazia (sem AAD): todo o custo fixo de
 *                um pacote, para cada versão e baseline registradas;
 *   setup        snowv_setup do modo AEAD + z(0) + z(1) (16 rodadas de
 *                inicialização + 2 blocos), igual em v1..v3;
 *   powers-ser   H^1..H^n em série (v2), n = 2, 4, 8;
 *   powers-tree  H^1..H^n em árvore (v3), n = 2, 4, 8;
 *   gfmul        um produto 128×128 com redução (Karatsuba, ghash_clmul.h);
 *   ossl-gcm-key EVP_EncryptInit_ex com chave e IV (expansão da chave AES-256
 *                + tabela de potências de H do OpenSSL): o que o AES-GCM
 *                pagaria se, como o SNOW-V-GCM, refizesse tudo por pacote;
 *   ossl-gcm-iv  EVP_EncryptInit_ex só com IV novo: o que o AES-GCM paga de
 *                fato por pacote com a chave fixa.
 *
 * Dois modos por item:
 *   tp   chamadas independentes (IV/entrada muda por contador): vazão, como
 *        num servidor com pacotes seguidos; a execução fora de ordem pode
 *        sobrepor chamadas vizinhas;
 *   lat  cada entrada depende da saída anterior: latência da chamada.
 *
 * Cada amostra mede k chamadas seguidas; reporta mediana, p10 e p90 por
 * chamada, já descontado o custo de uma leitura vazia do contador. As
 * chamadas são externas (não inlinadas), então incluem ~5 ciclos de call/ret
 * e passagem de argumentos.
 *
 * uso: build/breakdown [--cpu N] [--samples S] [--k K] [--out ARQ]
 */
#define _GNU_SOURCE
#include <getopt.h>
#include <immintrin.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <openssl/evp.h>

#include "breakdown.h"
#include "cycles.h"
#include "snowv_gcm.h"

#ifndef BENCH_CFLAGS
#define BENCH_CFLAGS "desconhecido"
#endif

enum { MODE_TP, MODE_LAT };
static const char *const mode_names[] = { "tp", "lat" };

static struct {
    int cpu, samples, k, warmup_ms;
    const char *out;
} opt = { 3, 2001, 32, 100, NULL };

static double ovh_cyc, ovh_ins;

/* Estado comum dos itens; buffers alinhados e pré-tocados. */
static struct {
    uint8_t key[32], iv[16], h[16], b[16], out[32], tag[16];
    const aead_impl *impl;
    int n;
    EVP_CIPHER_CTX *ctx;
} st __attribute__((aligned(64)));

static void die(const char *m)
{
    fprintf(stderr, "breakdown: %s\n", m);
    exit(1);
}

/*
 * Entrada nova por chamada: soma 1 aos 8 primeiros bytes com UMA escrita de
 * 16 bytes. Gravar só 8 bytes (memcpy em p + 4) e a chamada ler os 16 em
 * seguida falha o store forwarding (~15 ciclos a mais por chamada, medido).
 */
static inline void bump(uint8_t *p)
{
    __m128i v = _mm_loadu_si128((const __m128i *)p);
    _mm_storeu_si128((__m128i *)p, _mm_add_epi64(v, _mm_set_epi64x(0, 1)));
}

static inline void fold(uint8_t *dst, const uint8_t *src)   /* dst ^= src (16 B) */
{
    for (int i = 0; i < 16; i++)
        dst[i] ^= src[i];
}

/* ---- itens: k chamadas no modo dado ---- */

static void run_seal0(int mode, unsigned k)
{
    for (unsigned i = 0; i < k; i++) {
        if (mode == MODE_TP)
            bump(st.iv);
        else
            fold(st.iv, st.tag);
        if (st.impl->encrypt(st.key, st.iv, NULL, 0, NULL, 0, st.out, st.tag) != 0)
            die("encrypt falhou");
    }
}

static void run_setup(int mode, unsigned k)
{
    for (unsigned i = 0; i < k; i++) {
        if (mode == MODE_TP)
            bump(st.iv);
        else
            fold(st.iv, st.out);
        bd_v3_setup(st.key, st.iv, st.out);
    }
}

#define RUN_H(name, fn)                                    \
    static void name(int mode, unsigned k)                 \
    {                                                      \
        for (unsigned i = 0; i < k; i++) {                 \
            if (mode == MODE_TP)                           \
                bump(st.h);                                \
            else                                           \
                fold(st.h, st.out);                        \
            fn;                                            \
        }                                                  \
    }
RUN_H(run_pser, bd_v2_powers(st.h, st.n, st.out))
RUN_H(run_ptree, bd_v3_powers(st.h, st.n, st.out))
RUN_H(run_gfmul, bd_gfmul(st.h, st.b, st.out))

static void run_gcm_key(int mode, unsigned k)
{
    (void)mode;
    for (unsigned i = 0; i < k; i++) {
        bump(st.iv);
        if (EVP_EncryptInit_ex(st.ctx, NULL, NULL, st.key, st.iv) != 1)
            die("EVP_EncryptInit_ex (chave) falhou");
    }
}

static void run_gcm_iv(int mode, unsigned k)
{
    (void)mode;
    for (unsigned i = 0; i < k; i++) {
        bump(st.iv);
        if (EVP_EncryptInit_ex(st.ctx, NULL, NULL, NULL, st.iv) != 1)
            die("EVP_EncryptInit_ex (IV) falhou");
    }
}

/* ---- medição ---- */

static int cmp_dbl(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static uint64_t now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static void measure(FILE *out, const char *item, const char *variant, int mode,
                    void (*run)(int, unsigned))
{
    int S = opt.samples;
    unsigned k = (unsigned)opt.k;
    double *vc = malloc(sizeof(double) * (size_t)S * 2), *vi = vc + S;
    if (!vc)
        die("sem memória");

    uint64_t end = now_ns() + (uint64_t)opt.warmup_ms * 1000000u;
    do
        run(mode, k);
    while (now_ns() < end);

    for (int s = 0; s < S; s++) {
        cyc_sample a, b;
        cyc_read(&a);
        run(mode, k);
        cyc_read(&b);
        vc[s] = ((double)(b.cycles - a.cycles) - ovh_cyc) / k;
        vi[s] = ((double)(b.instr - a.instr) - ovh_ins) / k;
    }
    qsort(vc, (size_t)S, sizeof *vc, cmp_dbl);
    qsort(vi, (size_t)S, sizeof *vi, cmp_dbl);
    double med = vc[S / 2], p10 = vc[S / 10], p90 = vc[S - 1 - S / 10], ins = vi[S / 2];
    fprintf(out, "%s,%s,%s,%.1f,%.1f,%.1f,%.1f\n", item, variant, mode_names[mode], med,
            p10, p90, ins);
    fflush(out);
    fprintf(stderr, "  %-12s %-22s %-3s %8.1f cyc (p10 %.1f, p90 %.1f)  %7.1f instr\n", item,
            variant, mode_names[mode], med, p10, p90, ins);
    free(vc);
}

static void sysline(FILE *out, const char *key, const char *path)
{
    char buf[128] = "n/a";
    FILE *f = fopen(path, "r");
    if (f) {
        if (!fgets(buf, sizeof buf, f))
            strcpy(buf, "n/a");
        fclose(f);
    }
    buf[strcspn(buf, "\n")] = '\0';
    fprintf(out, "# %s: %s\n", key, buf);
}

int main(int argc, char **argv)
{
    static const struct option lo[] = {
        { "cpu", required_argument, 0, 'c' },     { "samples", required_argument, 0, 'n' },
        { "k", required_argument, 0, 'k' },       { "out", required_argument, 0, 'o' },
        { "warmup-ms", required_argument, 0, 'w' }, { 0, 0, 0, 0 },
    };
    int ch;
    while ((ch = getopt_long(argc, argv, "", lo, NULL)) != -1) {
        switch (ch) {
        case 'c': opt.cpu = atoi(optarg); break;
        case 'n': opt.samples = atoi(optarg); break;
        case 'k': opt.k = atoi(optarg); break;
        case 'o': opt.out = optarg; break;
        case 'w': opt.warmup_ms = atoi(optarg); break;
        default:
            fprintf(stderr, "uso: %s [--cpu N] [--samples S] [--k K] [--warmup-ms W] [--out ARQ]\n",
                    argv[0]);
            return 2;
        }
    }
    if (opt.samples < 11 || opt.k < 1)
        die("--samples >= 11 e --k >= 1");

    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(opt.cpu, &set);
    if (sched_setaffinity(0, sizeof set, &set) != 0 || sched_getcpu() != opt.cpu)
        die("não consegui fixar na cpu pedida");
    const char *why;
    cyc_source src = cyc_init(opt.cpu, &why);
    if (src == CYC_TSC)
        fprintf(stderr, "breakdown: AVISO: contador é o TSC (%s); ciclos ficam errados\n", why);
    cyc_overhead(2001, &ovh_cyc, &ovh_ins);

    FILE *out = stdout;
    if (opt.out && !(out = fopen(opt.out, "w")))
        die("não abri o arquivo de saída");
    char path[160];
    fprintf(out, "# tool: breakdown\n# cpu: %d\n# cycles_source: %s\n# cflags: %s\n", opt.cpu,
            cyc_source_name(src), BENCH_CFLAGS);
    fprintf(out, "# samples: %d\n# k: %d\n", opt.samples, opt.k);
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_governor", opt.cpu);
    sysline(out, "governor", path);
    sysline(out, "no_turbo", "/sys/devices/system/cpu/intel_pstate/no_turbo");
    fprintf(out, "item,variant,mode,cycles_median,cycles_p10,cycles_p90,instr_median\n");

    for (int i = 0; i < 32; i++)
        st.key[i] = (uint8_t)(0x11 * i + 3);
    for (int i = 0; i < 16; i++) {
        st.iv[i] = (uint8_t)(0x37 * i + 1);
        st.h[i] = (uint8_t)(0x5b * i + 7);
        st.b[i] = (uint8_t)(0x2d * i + 9);
    }

    /* 1. custo fixo total: seal de mensagem vazia */
    const aead_impl *const *tabs[] = { aead_versions, aead_baselines };
    for (int t = 0; t < 2; t++)
        for (const aead_impl *const *p = tabs[t]; *p; p++) {
            if (!impl_supported(*p))
                continue;
            st.impl = *p;
            for (int m = 0; m < 2; m++)
                measure(out, "seal0", (*p)->name, m, run_seal0);
        }

    /* 2. peças do SNOW-V-GCM */
    for (int m = 0; m < 2; m++)
        measure(out, "setup", "snowv_setup+z0+z1", m, run_setup);
    for (int m = 0; m < 2; m++)
        measure(out, "gfmul", "karatsuba+reduce", m, run_gfmul);
    static const int ns[] = { 2, 4, 8 };
    for (size_t i = 0; i < sizeof ns / sizeof *ns; i++) {
        char v[16];
        st.n = ns[i];
        snprintf(v, sizeof v, "n=%d", ns[i]);
        for (int m = 0; m < 2; m++)
            measure(out, "powers-ser", v, m, run_pser);
        if (cpu_features() & FEAT_VPCLMUL)
            for (int m = 0; m < 2; m++)
                measure(out, "powers-tree", v, m, run_ptree);
    }

    /* 3. AES-256-GCM do OpenSSL: chave por pacote vs só IV */
    if (!(st.ctx = EVP_CIPHER_CTX_new()) ||
        EVP_EncryptInit_ex(st.ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1 ||
        EVP_CIPHER_CTX_ctrl(st.ctx, EVP_CTRL_AEAD_SET_IVLEN, 12, NULL) != 1 ||
        EVP_EncryptInit_ex(st.ctx, NULL, NULL, st.key, st.iv) != 1)
        die("contexto AES-256-GCM");
    measure(out, "ossl-gcm-key", "aes256 key+iv", MODE_TP, run_gcm_key);
    measure(out, "ossl-gcm-iv", "iv only", MODE_TP, run_gcm_iv);
    EVP_CIPHER_CTX_free(st.ctx);

    if (out != stdout && fclose(out) != 0)
        die("erro ao gravar a saída");
    cyc_close();
    return 0;
}
