#ifndef BENCH_CYCLES_H
#define BENCH_CYCLES_H

#include <stdint.h>

typedef enum { CYC_PMU_RDPMC, CYC_PMU_READ, CYC_TSC } cyc_source;

typedef struct {
    uint64_t cycles;
    uint64_t instr;
} cyc_sample;

cyc_source cyc_init(int cpu, const char **why);

cyc_source  cyc_source_get(void);
const char *cyc_source_name(cyc_source s);
const char *cyc_pmu_desc(void);

void cyc_read(cyc_sample *s);

double cyc_sanity(uint64_t n, int reps);

void cyc_overhead(int reps, double *cycles, double *instr);

void cyc_close(void);

int cpulist_contains(const char *list, int cpu);

#endif
