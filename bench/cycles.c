/* Contador de ciclos de núcleo: perf_event + rdpmc, com fallbacks. Ver cycles.h. */
#define _GNU_SOURCE
#include "cycles.h"

#include <linux/perf_event.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef PERF_PMU_TYPE_SHIFT
#define PERF_PMU_TYPE_SHIFT 32
#endif

/* Codificações arquiteturais Intel (event | umask << 8). */
#define RAW_CYCLES 0x3c
#define RAW_INSTR  0xc0

static struct {
    cyc_source src;
    int fd[2];                                    /* 0 = ciclos (líder), 1 = instruções */
    volatile struct perf_event_mmap_page *pg[2];
    size_t pgsz;
    char desc[96];
} C = { .src = CYC_TSC, .fd = { -1, -1 } };

/* ---- utilidades ---- */

int cpulist_contains(const char *s, int cpu)
{
    while (s && *s) {
        char *end;
        long a = strtol(s, &end, 10), b;
        if (end == s)
            return 0;
        b = a;
        if (*end == '-')
            b = strtol(end + 1, &end, 10);
        if (cpu >= a && cpu <= b)
            return 1;
        s = (*end == ',') ? end + 1 : NULL;
    }
    return 0;
}

static int read_line(const char *path, char *buf, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    if (!fgets(buf, (int)n, f)) {
        fclose(f);
        return -1;
    }
    fclose(f);
    buf[strcspn(buf, "\n")] = '\0';
    return 0;
}

static int cmp_dbl(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double median(double *v, int n)
{
    qsort(v, (size_t)n, sizeof *v, cmp_dbl);
    return v[n / 2];
}

static inline uint64_t rdtsc_fenced(void)
{
    uint32_t lo, hi;
    __asm__ volatile("lfence\n\trdtsc\n\tlfence" : "=a"(lo), "=d"(hi) :: "memory");
    return ((uint64_t)hi << 32) | lo;
}

static inline uint64_t rdpmc(uint32_t idx)
{
    uint32_t lo, hi;
    __asm__ volatile("rdpmc" : "=a"(lo), "=d"(hi) : "c"(idx));
    return ((uint64_t)hi << 32) | lo;
}

/* ---- perf_event ---- */

static long peo(struct perf_event_attr *a, int group)
{
    return syscall(SYS_perf_event_open, a, 0, -1, group, 0);
}

static void close_fds(void)
{
    for (int i = 0; i < 2; i++) {
        if (C.pg[i])
            munmap((void *)C.pg[i], C.pgsz);
        if (C.fd[i] >= 0)
            close(C.fd[i]);
        C.pg[i] = NULL;
        C.fd[i] = -1;
    }
}

/* Abre o grupo {ciclos, instruções}; 0 se ok. */
static int open_group(uint32_t type, uint64_t cfg_cyc, uint64_t cfg_ins)
{
    struct perf_event_attr a;
    memset(&a, 0, sizeof a);
    a.size = sizeof a;
    a.type = type;
    a.config = cfg_cyc;
    a.disabled = 1;
    a.pinned = 1;
    a.exclude_kernel = 1;
    a.exclude_hv = 1;
    a.read_format = PERF_FORMAT_GROUP | PERF_FORMAT_TOTAL_TIME_ENABLED |
                    PERF_FORMAT_TOTAL_TIME_RUNNING;
    long fd = peo(&a, -1);
    if (fd < 0)
        return -1;
    C.fd[0] = (int)fd;

    a.config = cfg_ins;
    a.disabled = 0;
    a.pinned = 0;
    fd = peo(&a, C.fd[0]);
    if (fd < 0) {
        close_fds();
        return -1;
    }
    C.fd[1] = (int)fd;
    return 0;
}

struct grp_read { uint64_t nr, enabled, running, val[2]; };

static int group_read(struct grp_read *r)
{
    return read(C.fd[0], r, sizeof *r) == (ssize_t)sizeof *r && r->nr == 2 ? 0 : -1;
}

/* Lê um contador pela página mmap; 0 em *ok se rdpmc não está disponível. */
static inline uint64_t rd_mmap(volatile struct perf_event_mmap_page *pc, int *ok)
{
    uint32_t seq, idx;
    uint64_t count;
    do {
        seq = pc->lock;
        __asm__ volatile("" ::: "memory");
        idx = pc->index;
        count = pc->offset;
        if (!pc->cap_user_rdpmc || !idx) {
            *ok = 0;
            return 0;
        }
        uint64_t raw = rdpmc(idx - 1);
        unsigned w = pc->pmc_width;
        uint64_t zx = raw & (~0ull >> (64 - w));
        uint64_t sx = (uint64_t)((int64_t)(raw << (64 - w)) >> (64 - w));
        /* A fórmula documentada estende o sinal de `raw`, mas `offset` só é
         * coerente com ela quando o kernel atualizou a página logo após
         * reprogramar o contador (prev_count = -período, com sinal). Depois
         * de um read(), prev_count vira o valor cru sem sinal e o certo é
         * estender com zeros (observado no 7.2). As duas candidatas diferem
         * em exatamente 2^w; com contagem real < 2^w (~17 h a 4,5 GHz) a
         * errada é sempre a maior em aritmética sem sinal. */
        uint64_t cs = count + sx, cz = count + zx;
        count = cs < cz ? cs : cz;
        __asm__ volatile("" ::: "memory");
    } while (pc->lock != seq);
    return count;
}

/* Acha a PMU híbrida que cobre `cpu`; -1 se não há (máquina não híbrida). */
static long hybrid_pmu(int cpu, const char **name)
{
    static const char *const pmus[] = { "cpu_core", "cpu_atom", NULL };
    char path[128], buf[256];
    for (int i = 0; pmus[i]; i++) {
        snprintf(path, sizeof path, "/sys/bus/event_source/devices/%s/cpus", pmus[i]);
        if (read_line(path, buf, sizeof buf) != 0 || !cpulist_contains(buf, cpu))
            continue;
        snprintf(path, sizeof path, "/sys/bus/event_source/devices/%s/type", pmus[i]);
        if (read_line(path, buf, sizeof buf) != 0)
            continue;
        *name = pmus[i];
        return strtol(buf, NULL, 10);
    }
    return -1;
}

static void busy(void)
{
    uint64_t x = 0;
    for (int i = 0; i < 200000; i++) {
        x += (uint64_t)i;
        __asm__ volatile("" : "+r"(x));
    }
}

cyc_source cyc_init(int cpu, const char **why)
{
    const char *force = getenv("BENCH_CYCLES"), *pmu = "cpu";
    static char whybuf[160];
    whybuf[0] = '\0';
    if (why)
        *why = whybuf;
    C.src = CYC_TSC;
    snprintf(C.desc, sizeof C.desc, "none (rdtsc)");

    if (force && strcmp(force, "tsc") == 0) {
        snprintf(whybuf, sizeof whybuf, "forçado por BENCH_CYCLES=tsc");
        return C.src;
    }

    long type = hybrid_pmu(cpu, &pmu);
    int ok;
    if (type >= 0) {
        ok = !(force && strcmp(force, "raw") == 0) &&
             open_group(PERF_TYPE_HARDWARE,
                        ((uint64_t)type << PERF_PMU_TYPE_SHIFT) | PERF_COUNT_HW_CPU_CYCLES,
                        ((uint64_t)type << PERF_PMU_TYPE_SHIFT) | PERF_COUNT_HW_INSTRUCTIONS) == 0;
        if (ok)
            snprintf(C.desc, sizeof C.desc, "%s type=%ld ext-hw", pmu, type);
        else if ((ok = open_group((uint32_t)type, RAW_CYCLES, RAW_INSTR) == 0))
            snprintf(C.desc, sizeof C.desc, "%s type=%ld raw 0x3c/0xc0", pmu, type);
    } else {
        ok = open_group(PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES,
                        PERF_COUNT_HW_INSTRUCTIONS) == 0;
        if (ok)
            snprintf(C.desc, sizeof C.desc, "generic hw");
    }
    if (!ok) {
        snprintf(whybuf, sizeof whybuf, "perf_event_open falhou (%m); usando rdtsc");
        return C.src;
    }

    ioctl(C.fd[0], PERF_EVENT_IOC_RESET, PERF_IOC_FLAG_GROUP);
    ioctl(C.fd[0], PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP);
    busy();

    /* Grupo realmente contando, sem multiplexação? */
    struct grp_read r;
    if (group_read(&r) != 0 || r.enabled != r.running || r.val[0] == 0 || r.val[1] == 0) {
        snprintf(whybuf, sizeof whybuf,
                 "grupo PMU não conta (erro/multiplexação); usando rdtsc");
        close_fds();
        return C.src;
    }
    C.src = CYC_PMU_READ;

    if (force && strcmp(force, "read") == 0) {
        snprintf(whybuf, sizeof whybuf, "rdpmc desligado por BENCH_CYCLES=read");
        return C.src;
    }

    C.pgsz = (size_t)sysconf(_SC_PAGESIZE);
    for (int i = 0; i < 2; i++) {
        void *p = mmap(NULL, C.pgsz, PROT_READ, MAP_SHARED, C.fd[i], 0);
        if (p == MAP_FAILED) {
            snprintf(whybuf, sizeof whybuf, "mmap do evento falhou (%m); usando read()");
            return C.src;
        }
        C.pg[i] = p;
    }

    /* rdpmc disponível e coerente com read()? (a <= b <= c em ambos) */
    int rok = 1;
    uint64_t a0 = rd_mmap(C.pg[0], &rok), a1 = rd_mmap(C.pg[1], &rok);
    if (rok && group_read(&r) == 0) {
        uint64_t c0 = rd_mmap(C.pg[0], &rok), c1 = rd_mmap(C.pg[1], &rok);
        if (rok && a0 <= r.val[0] && r.val[0] <= c0 && a1 <= r.val[1] && r.val[1] <= c1) {
            C.src = CYC_PMU_RDPMC;
            return C.src;
        }
        snprintf(whybuf, sizeof whybuf, rok ? "rdpmc incoerente com read(); usando read()"
                                            : "cap_user_rdpmc=0 ou evento sem índice; usando read()");
    } else {
        snprintf(whybuf, sizeof whybuf, "cap_user_rdpmc=0 ou evento sem índice; usando read()");
    }
    return C.src;
}

cyc_source cyc_source_get(void) { return C.src; }

const char *cyc_source_name(cyc_source s)
{
    switch (s) {
    case CYC_PMU_RDPMC: return "pmu-rdpmc";
    case CYC_PMU_READ:  return "pmu-read";
    default:            return "tsc";
    }
}

const char *cyc_pmu_desc(void) { return C.desc; }

void cyc_read(cyc_sample *s)
{
    struct grp_read r;
    switch (C.src) {
    case CYC_PMU_RDPMC: {
        int ok = 1;
        __asm__ volatile("lfence" ::: "memory");
        s->cycles = rd_mmap(C.pg[0], &ok);
        s->instr = rd_mmap(C.pg[1], &ok);
        __asm__ volatile("lfence" ::: "memory");
        if (ok)
            return;
        /* evento momentaneamente fora do contador: cai para read() */
    }
    /* fallthrough */
    case CYC_PMU_READ:
        if (group_read(&r) == 0) {
            s->cycles = r.val[0];
            s->instr = r.val[1];
        } else {
            s->cycles = s->instr = 0;
        }
        return;
    default:
        s->cycles = rdtsc_fenced();
        s->instr = 0;
    }
}

/* ---- autoverificação ---- */

/* `iters` × 100 adds reg-reg dependentes. Reg-reg de propósito: P-cores
 * recentes podem dobrar adds com imediato pequeno no renomeador. */
static uint64_t add_chain(uint64_t iters, uint64_t b)
{
    uint64_t a = 0;
    __asm__ volatile("1:\n\t"
                     ".rept 100\n\t"
                     "add %[b], %[a]\n\t"
                     ".endr\n\t"
                     "dec %[n]\n\t"
                     "jnz 1b"
                     : [a] "+r"(a), [n] "+r"(iters)
                     : [b] "r"(b)
                     : "cc");
    return a;
}

double cyc_sanity(uint64_t n, int reps)
{
    uint64_t iters = n / 100 ? n / 100 : 1, b = (uint64_t)getpid() | 1, sink = 0;
    double *v = malloc(sizeof *v * (size_t)reps);
    if (!v)
        return 0;
    sink += add_chain(iters, b);   /* aquece */
    for (int i = 0; i < reps; i++) {
        cyc_sample s0, s1;
        cyc_read(&s0);
        sink += add_chain(iters, b);
        cyc_read(&s1);
        v[i] = (double)(s1.cycles - s0.cycles) / (double)(iters * 100);
    }
    __asm__ volatile("" :: "r"(sink));
    double m = median(v, reps);
    free(v);
    return m;
}

void cyc_overhead(int reps, double *cycles, double *instr)
{
    double *vc = malloc(sizeof *vc * (size_t)reps * 2), *vi = vc + reps;
    if (!vc) {
        *cycles = *instr = 0;
        return;
    }
    for (int i = 0; i < reps; i++) {
        cyc_sample s0, s1;
        cyc_read(&s0);
        cyc_read(&s1);
        vc[i] = (double)(s1.cycles - s0.cycles);
        vi[i] = (double)(s1.instr - s0.instr);
    }
    *cycles = median(vc, reps);
    *instr = median(vi, reps);
    free(vc);
}

void cyc_close(void)
{
    close_fds();
    C.src = CYC_TSC;
}
