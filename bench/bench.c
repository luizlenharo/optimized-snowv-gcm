#define _GNU_SOURCE
#include <getopt.h>
#include <immintrin.h>
#include <math.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#include <openssl/crypto.h>

#include "cycles.h"
#include "impls.h"
#include "snowv_gcm.h"
#include "util.h"

#ifndef BENCH_CFLAGS
#define BENCH_CFLAGS "unknown"
#endif

#define CSV_HEADER "impl,op,size,aadlen,samples,cycles_median,cycles_p10,cycles_p90," \
                   "cpb_median,instr_median,ipc,ns_median,gbps_median,cycles_source"

#define MAX_IMPLS      32
#define MAX_SIZES      64
#define MIN_SAMPLE_CYC 2000.0
#define MIN_SAMPLE_READ 50000.0
#define MAX_BATCH      4096
#define RING_MAX       16
#define RING_BYTES     32768
#define SANITY_TOL     0.10

enum { OP_SEAL, OP_OPEN, OP_KS, N_OPS };
static const char *const op_names[N_OPS] = { "seal", "open", "keystream" };

static struct {
    const aead_impl *impls[MAX_IMPLS];
    int nimpls;
    unsigned opmask;
    size_t sizes[MAX_SIZES];
    int nsizes;
    size_t aadlen;
    int cpu;
    int force;
    int samples;
    int warmup_ms;
    const char *out;
    int check_counter;
} opt = {
    .opmask = (1u << N_OPS) - 1,
    .cpu = -1,
    .samples = 1001,
    .warmup_ms = 200,
};

static void die(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));
static void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("bench: ", stderr);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

static inline uint64_t now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static void *xalloc(size_t n)
{
    n = (n + 63) & ~(size_t)63;
    void *p = aligned_alloc(64, n ? n : 64);
    if (!p)
        die("out of memory");
    memset(p, 0x5a, n ? n : 64);
    return p;
}

static const char *sysread(const char *path, char *buf, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f || !fgets(buf, (int)n, f)) {
        if (f)
            fclose(f);
        snprintf(buf, n, "n/a");
        return buf;
    }
    fclose(f);
    buf[strcspn(buf, "\n")] = '\0';
    return buf;
}

static const char *cpufile(int cpu, const char *rel, char *buf, size_t n)
{
    char path[160];
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/%s", cpu, rel);
    return sysread(path, buf, n);
}

static int cmp_dbl(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double pct(const double *v, int n, double p)
{
    int i = (int)lround(p * (n - 1));
    return v[i < 0 ? 0 : i >= n ? n - 1 : i];
}

static double median(double *v, int n)
{
    qsort(v, (size_t)n, sizeof *v, cmp_dbl);
    return v[n / 2];
}

static int is_pcore(int cpu, int *hybrid)
{
    char buf[256];
    sysread("/sys/devices/cpu_core/cpus", buf, sizeof buf);
    *hybrid = strcmp(buf, "n/a") != 0;
    return *hybrid ? cpulist_contains(buf, cpu) : 1;
}

static int default_cpu(void)
{
    char buf[256];
    int hybrid;
    if (is_pcore(3, &hybrid))
        return 3;
    sysread("/sys/devices/cpu_core/cpus", buf, sizeof buf);
    for (int c = 1; c < 1024; c++)
        if (cpulist_contains(buf, c))
            return c;
    return 0;
}

static const char *siblings(int cpu, char *out, size_t n)
{
    char list[128];
    size_t len = 0;
    cpufile(cpu, "topology/thread_siblings_list", list, sizeof list);
    out[0] = '\0';
    for (int c = 0; c < 1024; c++)
        if (c != cpu && cpulist_contains(list, c))
            len += (size_t)snprintf(out + len, n - len, "%s%d", len ? " " : "", c);
    if (!len)
        snprintf(out, n, "none");
    return out;
}

static void pin(int cpu)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof set, &set) != 0)
        die("sched_setaffinity(cpu %d): %m", cpu);
    if (sched_getcpu() != cpu)
        die("could not run on cpu %d", cpu);
}

typedef struct {
    uint8_t iv[AEAD_IV_BYTES];
    uint8_t tag[AEAD_TAG_BYTES];
    uint8_t *ct;
} ring_ent;

typedef struct {
    const aead_impl *impl;
    size_t len, aadlen;
    uint8_t key[AEAD_KEY_BYTES];
    uint8_t iv[AEAD_IV_BYTES];
    uint8_t *aad, *pt, *ct, *out;
    uint8_t tag[AEAD_TAG_BYTES];
    ring_ent ring[RING_MAX];
    int nring, ri;
} bctx;

static inline void iv_bump(bctx *c)
{
    __m128i v = _mm_loadu_si128((const __m128i *)c->iv);
    _mm_storeu_si128((__m128i *)c->iv, _mm_add_epi64(v, _mm_set_epi64x(0, 1)));
}

static int batch(bctx *c, int op, unsigned k)
{
    const aead_impl *im = c->impl;
    int bad = 0;
    switch (op) {
    case OP_SEAL:
        for (unsigned i = 0; i < k; i++) {
            iv_bump(c);
            bad |= im->encrypt(c->key, c->iv, c->aad, c->aadlen, c->pt, c->len, c->ct, c->tag);
        }
        break;
    case OP_OPEN:
        for (unsigned i = 0; i < k; i++) {
            ring_ent *e = &c->ring[c->ri];
            if (++c->ri == c->nring)
                c->ri = 0;
            bad |= im->decrypt(c->key, e->iv, c->aad, c->aadlen, e->ct, c->len, e->tag, c->out);
        }
        break;
    case OP_KS:
        for (unsigned i = 0; i < k; i++) {
            iv_bump(c);
            im->keystream(c->key, c->iv, c->out, c->len);
        }
        break;
    }
    return bad;
}

static void check_impl(bctx *c, rng_t *r)
{
    const aead_impl *im = c->impl;
    size_t n = c->len;
    uint8_t tag[AEAD_TAG_BYTES], tag2[AEAD_TAG_BYTES];
    uint8_t *ct2 = xalloc(n), *ks = xalloc(n);

    rng_bytes(r, c->pt, n);
    rng_bytes(r, c->aad, c->aadlen);
    iv_bump(c);
    if (im->encrypt(c->key, c->iv, c->aad, c->aadlen, c->pt, n, c->ct, tag) != 0)
        die("%s/%zu: encrypt returned an error", im->name, n);
    if (im->decrypt(c->key, c->iv, c->aad, c->aadlen, c->ct, n, tag, c->out) != 0)
        die("%s/%zu: decrypt rejected its own tag", im->name, n);
    if (memcmp(c->out, c->pt, n) != 0)
        die("%s/%zu: seal->open does not round-trip", im->name, n);
    if (n >= 16 && memcmp(c->ct, c->pt, n) == 0)
        die("%s/%zu: ct == pt", im->name, n);
    tag[AEAD_TAG_BYTES - 1] ^= 1;
    if (im->decrypt(c->key, c->iv, c->aad, c->aadlen, c->ct, n, tag, c->out) == 0)
        die("%s/%zu: decrypt accepted a wrong tag", im->name, n);
    tag[AEAD_TAG_BYTES - 1] ^= 1;
    uint8_t iv0[AEAD_IV_BYTES];
    memcpy(iv0, c->iv, sizeof iv0);
    iv_bump(c);
    if (im->encrypt(c->key, c->iv, c->aad, c->aadlen, c->pt, n, ct2, tag2) != 0 ||
        (memcmp(ct2, c->ct, n) == 0 && memcmp(tag2, tag, sizeof tag) == 0))
        die("%s/%zu: a new IV does not change the output", im->name, n);

    if (im->keystream && (opt.opmask & (1u << OP_KS))) {
        im->keystream(c->key, iv0, c->out, n);
        im->keystream(c->key, iv0, ks, n);
        int zero = 1;
        for (size_t i = 0; i < n; i++)
            zero &= c->out[i] == 0;
        if (memcmp(c->out, ks, n) != 0 || (zero && n >= 16))
            die("%s/%zu: keystream not deterministic or all zero", im->name, n);
        im->keystream(c->key, c->iv, ks, n);
        if (n >= 16 && memcmp(c->out, ks, n) == 0)
            die("%s/%zu: keystream does not depend on the IV", im->name, n);
    }
    free(ct2);
    free(ks);
}

static void fill_ring(bctx *c)
{
    size_t per = (c->len + 63) & ~(size_t)63;
    int n = (int)(RING_BYTES / per);
    c->nring = n < 2 ? 2 : n > RING_MAX ? RING_MAX : n;
    c->ri = 0;
    for (int i = 0; i < c->nring; i++) {
        ring_ent *e = &c->ring[i];
        iv_bump(c);
        memcpy(e->iv, c->iv, sizeof e->iv);
        if (c->impl->encrypt(c->key, e->iv, c->aad, c->aadlen, c->pt, c->len, e->ct, e->tag) != 0)
            die("%s/%zu: encrypt failed while building the ring", c->impl->name, c->len);
    }
}

typedef struct {
    double ovh_cyc, ovh_ins, ovh_ns;
    double *vc, *vi, *vn;
} meas;

static void warmup(bctx *c, int op)
{
    uint64_t end = now_ns() + (uint64_t)opt.warmup_ms * 1000000u;
    do {
        if (batch(c, op, 8))
            die("%s %s %zu: call failed during warm-up", c->impl->name, op_names[op], c->len);
    } while (now_ns() < end);
}

static double min_sample(void)
{
    return cyc_source_get() == CYC_PMU_READ ? MIN_SAMPLE_READ : MIN_SAMPLE_CYC;
}

static unsigned choose_k(bctx *c, int op, meas *m)
{
    double v[31];
    for (int i = 0; i < 31; i++) {
        cyc_sample a, b;
        cyc_read(&a);
        batch(c, op, 1);
        cyc_read(&b);
        v[i] = (double)(b.cycles - a.cycles) - m->ovh_cyc;
    }
    double c1 = median(v, 31);
    if (c1 < 1)
        c1 = 1;
    double k = ceil(min_sample() / c1);
    return k < 1 ? 1 : k > MAX_BATCH ? MAX_BATCH : (unsigned)k;
}

static void measure(FILE *out, bctx *c, int op, meas *m)
{
    int S = opt.samples;
    warmup(c, op);
    unsigned k = choose_k(c, op, m);
    int bad = 0;

    for (int s = 0; s < S; s++) {
        cyc_sample a, b;
        uint64_t t0 = now_ns();
        cyc_read(&a);
        bad |= batch(c, op, k);
        cyc_read(&b);
        uint64_t t1 = now_ns();
        m->vc[s] = ((double)(b.cycles - a.cycles) - m->ovh_cyc) / k;
        m->vi[s] = ((double)(b.instr - a.instr) - m->ovh_ins) / k;
        m->vn[s] = ((double)(t1 - t0) - m->ovh_ns) / k;
    }
    if (bad)
        die("%s %s %zu: call failed during measurement", c->impl->name, op_names[op], c->len);

    qsort(m->vc, (size_t)S, sizeof *m->vc, cmp_dbl);
    double cmed = pct(m->vc, S, 0.5), c10 = pct(m->vc, S, 0.1), c90 = pct(m->vc, S, 0.9);
    double imed = median(m->vi, S), nmed = median(m->vn, S);
    int tsc = cyc_source_get() == CYC_TSC;
    double cpb = cmed / (double)c->len;
    double gbps = (double)c->len * 8.0 / nmed;
    double ipc = tsc ? NAN : imed / cmed;
    if (tsc)
        imed = NAN;

    fprintf(out, "%s,%s,%zu,%zu,%d,%.1f,%.1f,%.1f,%.4f,%.1f,%.3f,%.2f,%.4f,%s\n",
            c->impl->name, op_names[op], c->len, c->aadlen, S, cmed, c10, c90, cpb,
            imed, ipc, nmed, gbps, cyc_source_name(cyc_source_get()));
    fflush(out);
    fprintf(stderr, "  %-22s %-9s %6zu B  k=%-4u %9.1f cyc  %7.3f cpb  %7.3f Gbps"
                    "  ipc %.2f  %.2f GHz\n",
            c->impl->name, op_names[op], c->len, k, cmed, cpb, gbps, ipc, cmed / nmed);
}

static void calibrate(meas *m)
{
    int n = 2001;
    double *vn = malloc(sizeof *vn * (size_t)n);
    if (!vn)
        die("out of memory");
    cyc_overhead(n, &m->ovh_cyc, &m->ovh_ins);
    for (int i = 0; i < n; i++) {
        cyc_sample a, b;
        uint64_t t0 = now_ns();
        cyc_read(&a);
        cyc_read(&b);
        vn[i] = (double)(now_ns() - t0);
    }
    m->ovh_ns = median(vn, n);
    free(vn);
}

static void iso_date(char *buf, size_t n)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    size_t l = strftime(buf, n, "%Y-%m-%dT%H:%M:%S%z", &tm);
    if (l >= 5 && l + 1 < n) {
        memmove(buf + l - 1, buf + l - 2, 3);
        buf[l - 2] = ':';
    }
}

static void cpu_model(char *buf, size_t n)
{
    FILE *f = fopen("/proc/cpuinfo", "r");
    char line[512];
    snprintf(buf, n, "n/a");
    while (f && fgets(line, sizeof line, f)) {
        char *p;
        if (strncmp(line, "model name", 10) == 0 && (p = strchr(line, ':'))) {
            p += 1 + (p[1] == ' ');
            p[strcspn(p, "\n")] = '\0';
            snprintf(buf, n, "%s", p);
            break;
        }
    }
    if (f)
        fclose(f);
}

static void write_meta(FILE *out, double ratio, const meas *m, const char *sib)
{
    char b[512];
    struct utsname u;
    iso_date(b, sizeof b);
    fprintf(out, "# date: %s\n", b);
    cpu_model(b, sizeof b);
    fprintf(out, "# cpu_model: %s\n", b);
    fprintf(out, "# pinned_cpu: %d\n", opt.cpu);
    fprintf(out, "# sibling_cpu: %s\n", sib);
    int hybrid, pc = is_pcore(opt.cpu, &hybrid);
    fprintf(out, "# core_type: %s\n", !hybrid ? "n/a" : pc ? "P" : "E");
    fprintf(out, "# governor: %s\n", cpufile(opt.cpu, "cpufreq/scaling_governor", b, sizeof b));
    fprintf(out, "# no_turbo: %s\n", sysread("/sys/devices/system/cpu/intel_pstate/no_turbo", b, sizeof b));
    fprintf(out, "# cur_freq_khz: %s\n", cpufile(opt.cpu, "cpufreq/scaling_cur_freq", b, sizeof b));
    fprintf(out, "# epp: %s\n", cpufile(opt.cpu, "cpufreq/energy_performance_preference", b, sizeof b));
    fprintf(out, "# cycles_source: %s\n", cyc_source_name(cyc_source_get()));
    fprintf(out, "# pmu: %s\n", cyc_pmu_desc());
    fprintf(out, "# counter_sanity_ratio: %.4f\n", ratio);
    fprintf(out, "# counter_overhead_cycles: %.1f\n", m->ovh_cyc);
    if (cyc_source_get() == CYC_TSC)
        fprintf(out, "# warning: cycles are TSC ticks at nominal frequency, not core cycles; "
                     "cpb is WRONG under turbo/frequency scaling; instr/ipc unavailable\n");
    uname(&u);
    fprintf(out, "# kernel: %s\n", u.release);
#ifdef __clang__
    fprintf(out, "# compiler: clang %s\n", __clang_version__);
#else
    fprintf(out, "# compiler: gcc %s\n", __VERSION__);
#endif
    fprintf(out, "# cflags: %s\n", BENCH_CFLAGS);
    fprintf(out, "# openssl_version: %s\n", OpenSSL_version(OPENSSL_VERSION));
    fprintf(out, "# samples: %d\n", opt.samples);
    fprintf(out, "# warmup_ms: %d\n", opt.warmup_ms);
    fprintf(out, "# notes: values per call (batches of k calls when a call < %.0f cycles); "
                 "ipc = instr_median / cycles_median; gbps = size*8 / ns_median\n",
            min_sample());
    fprintf(out, "%s\n", CSV_HEADER);
    fflush(out);
}

static void usage(FILE *f)
{
    fprintf(f,
        "usage: bench [--impl NAME]... [--op seal|open|keystream|all] [--sizes 64,128,...]\n"
        "             [--aad N] [--cpu N] [--force] [--samples N] [--warmup-ms N]\n"
        "             [--out FILE] [--list] [--check-counter]\n"
        "  --impl           repeatable; default: all supported versions and baselines\n"
        "  --op             default all (keystream only where the hook exists)\n"
        "  --sizes          default 64,128,256,512,1024,2048,4096,8192,16384\n"
        "  --aad            AAD bytes per packet (default 0)\n"
        "  --cpu            CPU to pin to (default 3; must be a P-core, or --force)\n"
        "  --samples        samples per point (default 1001)\n"
        "  --warmup-ms      warm-up per (impl, op, size) (default 200)\n"
        "  --out            output CSV (default stdout)\n"
        "  --list           list the implementations and exit\n"
        "  --check-counter  only the counter self-check; exits != 0 outside tolerance\n"
        "  $BENCH_CYCLES=raw|read|tsc forces a lower counting path (tests)\n");
}

static long parse_num(const char *s, const char *what, long min)
{
    char *end;
    long v = strtol(s, &end, 10);
    if (end == s || *end || v < min)
        die("invalid %s: '%s'", what, s);
    return v;
}

static void parse_args(int argc, char **argv)
{
    static const struct option lo[] = {
        { "impl", required_argument, 0, 'i' },
        { "op", required_argument, 0, 'o' },
        { "sizes", required_argument, 0, 's' },
        { "aad", required_argument, 0, 'a' },
        { "cpu", required_argument, 0, 'c' },
        { "force", no_argument, 0, 'f' },
        { "samples", required_argument, 0, 'n' },
        { "warmup-ms", required_argument, 0, 'w' },
        { "out", required_argument, 0, 'O' },
        { "list", no_argument, 0, 'l' },
        { "check-counter", no_argument, 0, 'C' },
        { "help", no_argument, 0, 'h' },
        { 0, 0, 0, 0 },
    };
    int ch;
    while ((ch = getopt_long(argc, argv, "", lo, NULL)) != -1) {
        switch (ch) {
        case 'i': {
            const aead_impl *im = impl_find(optarg);
            if (!im)
                die("unknown implementation: %s (see --list)", optarg);
            if (!impl_supported(im))
                die("%s needs features missing on this CPU", optarg);
            if (opt.nimpls == MAX_IMPLS)
                die("too many --impl");
            opt.impls[opt.nimpls++] = im;
            break;
        }
        case 'o':
            if (strcmp(optarg, "all") == 0)
                opt.opmask = (1u << N_OPS) - 1;
            else {
                int i;
                for (i = 0; i < N_OPS && strcmp(optarg, op_names[i]) != 0; i++)
                    ;
                if (i == N_OPS)
                    die("invalid --op: %s", optarg);
                opt.opmask = 1u << i;
            }
            break;
        case 's': {
            char *dup = strdup(optarg), *save = NULL;
            opt.nsizes = 0;
            for (char *t = strtok_r(dup, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
                if (opt.nsizes == MAX_SIZES)
                    die("too many sizes");
                opt.sizes[opt.nsizes++] = (size_t)parse_num(t, "size", 1);
            }
            free(dup);
            break;
        }
        case 'a': opt.aadlen = (size_t)parse_num(optarg, "--aad", 0); break;
        case 'c': opt.cpu = (int)parse_num(optarg, "--cpu", 0); break;
        case 'f': opt.force = 1; break;
        case 'n': opt.samples = (int)parse_num(optarg, "--samples", 1); break;
        case 'w': opt.warmup_ms = (int)parse_num(optarg, "--warmup-ms", 0); break;
        case 'O': opt.out = optarg; break;
        case 'l': impl_list(stdout); exit(0);
        case 'C': opt.check_counter = 1; break;
        case 'h': usage(stdout); exit(0);
        default: usage(stderr); exit(2);
        }
    }
    if (optind < argc)
        die("unexpected argument: %s", argv[optind]);

    if (!opt.nsizes) {
        static const size_t def[] = { 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384 };
        for (size_t i = 0; i < sizeof def / sizeof *def; i++)
            opt.sizes[opt.nsizes++] = def[i];
    }
    if (!opt.nimpls) {
        const aead_impl *const *tabs[] = { aead_versions, aead_baselines };
        for (int t = 0; t < 2; t++)
            for (const aead_impl *const *p = tabs[t]; *p; p++)
                if (impl_supported(*p) && opt.nimpls < MAX_IMPLS)
                    opt.impls[opt.nimpls++] = *p;
        if (!opt.nimpls)
            die("no supported implementation");
    }
}

int main(int argc, char **argv)
{
    parse_args(argc, argv);

    int hybrid;
    if (opt.cpu < 0)
        opt.cpu = default_cpu();
    if (!is_pcore(opt.cpu, &hybrid) && !opt.force)
        die("cpu %d is not a P-core (/sys/devices/cpu_core/cpus); use --force to measure anyway",
            opt.cpu);
    pin(opt.cpu);
    if (opt.cpu == 0)
        fprintf(stderr, "bench: WARNING: cpu 0 handles most interrupts; prefer another one\n");
    char sib[64];
    siblings(opt.cpu, sib, sizeof sib);
    fprintf(stderr, "bench: pinned to cpu %d%s; SMT sibling: %s%s\n", opt.cpu,
            hybrid ? (is_pcore(opt.cpu, &hybrid) ? " (P-core)" : " (NOT a P-core!)") : "",
            sib, strcmp(sib, "none") ? " — keep it idle" : "");

    const char *why;
    cyc_source src = cyc_init(opt.cpu, &why);
    fprintf(stderr, "bench: cycle source %s [%s]%s%s\n", cyc_source_name(src), cyc_pmu_desc(),
            *why ? " — " : "", why);
    double ratio = cyc_sanity(10000000, 11);
    int sane = src != CYC_TSC && fabs(ratio - 1.0) <= SANITY_TOL;
    fprintf(stderr, "bench: counter self-check: %.4f cycles/add (expected 1.0 ± %.0f%%) %s\n",
            ratio, SANITY_TOL * 100, sane ? "ok" : "OUT OF TOLERANCE");
    if (opt.check_counter) {
        printf("cycles_source: %s\ncounter_sanity_ratio: %.4f\n", cyc_source_name(src), ratio);
        return sane ? 0 : 1;
    }
    if (src == CYC_TSC)
        fprintf(stderr, "bench: WARNING: using TSC; cpb is wrong under turbo/frequency scaling\n");

    meas m;
    calibrate(&m);
    fprintf(stderr, "bench: empty sample cost: %.1f cycles, %.1f instr, %.1f ns\n",
            m.ovh_cyc, m.ovh_ins, m.ovh_ns);
    m.vc = malloc(sizeof(double) * (size_t)opt.samples * 3);
    if (!m.vc)
        die("out of memory");
    m.vi = m.vc + opt.samples;
    m.vn = m.vi + opt.samples;

    FILE *out = stdout;
    if (opt.out && !(out = fopen(opt.out, "w")))
        die("could not open %s: %m", opt.out);
    write_meta(out, ratio, &m, sib);

    size_t maxn = 0;
    for (int i = 0; i < opt.nsizes; i++)
        if (opt.sizes[i] > maxn)
            maxn = opt.sizes[i];
    rng_t r;
    rng_seed(&r, 0x534e4f57u);
    bctx *c = xalloc(sizeof *c);
    memset(c, 0, sizeof *c);
    rng_bytes(&r, c->key, sizeof c->key);
    rng_bytes(&r, c->iv, sizeof c->iv);
    c->aadlen = opt.aadlen;
    c->aad = xalloc(opt.aadlen);
    rng_bytes(&r, c->aad, opt.aadlen);
    c->pt = xalloc(maxn);
    c->ct = xalloc(maxn);
    c->out = xalloc(maxn);
    for (int i = 0; i < RING_MAX; i++)
        c->ring[i].ct = xalloc(maxn);

    for (int ii = 0; ii < opt.nimpls; ii++) {
        c->impl = opt.impls[ii];
        fprintf(stderr, "bench: %s — %s\n", c->impl->name, c->impl->desc);
        for (int si = 0; si < opt.nsizes; si++) {
            c->len = opt.sizes[si];
            check_impl(c, &r);
        }
        for (int op = 0; op < N_OPS; op++) {
            if (!(opt.opmask & (1u << op)))
                continue;
            if (op == OP_KS && !c->impl->keystream) {
                if (opt.opmask == (1u << OP_KS))
                    fprintf(stderr, "bench: %s has no keystream; skipping\n", c->impl->name);
                continue;
            }
            for (int si = 0; si < opt.nsizes; si++) {
                c->len = opt.sizes[si];
                rng_bytes(&r, c->pt, c->len);
                if (op == OP_OPEN)
                    fill_ring(c);
                measure(out, c, op, &m);
            }
        }
    }

    char b[64];
    fprintf(stderr, "bench: cur_freq_khz at the end: %s\n",
            cpufile(opt.cpu, "cpufreq/scaling_cur_freq", b, sizeof b));
    if (out != stdout && fclose(out) != 0)
        die("error writing %s", opt.out);
    cyc_close();
    return 0;
}
