/*
 * Contador de ciclos de núcleo para o benchmark.
 *
 * Três fontes, em ordem de preferência:
 *   pmu-rdpmc  perf_event (ciclos + instruções num grupo, só espaço de usuário)
 *              lido com rdpmc pela página mmap do evento — ~30 ciclos/leitura;
 *   pmu-read   mesmos eventos lidos com read() (uma syscall por leitura);
 *   tsc        último recurso: rdtsc. O TSC anda na frequência NOMINAL, não no
 *              clock do núcleo; com turbo, cpb derivado dele está ERRADO.
 *              Instruções ficam indisponíveis (NAN).
 *
 * Em máquina híbrida os eventos são ligados à PMU cujo `cpus` contém a CPU
 * fixada (cpu_core para P-cores, cpu_atom para E-cores), via tipo de hardware
 * estendido: config = (tipo_pmu << 32) | PERF_COUNT_HW_*. Se o kernel
 * recusar, usa a PMU diretamente com a codificação crua (0x3c / 0xc0).
 *
 * $BENCH_CYCLES=raw|read|tsc força um caminho inferior (para testar os
 * fallbacks): raw pula o tipo estendido, read desliga rdpmc, tsc pula a PMU.
 *
 * Uso: fixar a thread numa CPU, cyc_init(cpu), depois pares cyc_read().
 * Não é thread-safe; uma instância por processo.
 */
#ifndef BENCH_CYCLES_H
#define BENCH_CYCLES_H

#include <stdint.h>

typedef enum { CYC_PMU_RDPMC, CYC_PMU_READ, CYC_TSC } cyc_source;

typedef struct {
    uint64_t cycles;
    uint64_t instr;   /* 0 com a fonte tsc */
} cyc_sample;

/* Abre os contadores para a thread atual, que já deve estar fixada em `cpu`.
 * Sempre devolve uma fonte utilizável (no pior caso, tsc); `why` (pode ser
 * NULL) recebe um texto curto explicando quedas de fonte. */
cyc_source cyc_init(int cpu, const char **why);

cyc_source  cyc_source_get(void);
const char *cyc_source_name(cyc_source s);   /* "pmu-rdpmc", "pmu-read", "tsc" */
const char *cyc_pmu_desc(void);              /* ex.: "cpu_core type=4 ext-hw" */

/* Leitura instantânea (cumulativa) dos contadores. */
void cyc_read(cyc_sample *s);

/*
 * Cadeia dependente de `n` adds reg-reg (asm inline) medida com a fonte
 * atual; devolve ciclos/add (mediana de `reps` repetições). Com PMU deve dar
 * ≈ 1,0; com tsc dá ≈ f_tsc ÷ f_núcleo (e denuncia o problema).
 */
double cyc_sanity(uint64_t n, int reps);

/* Custo de uma medição vazia (dois cyc_read seguidos), mediana de `reps`. */
void cyc_overhead(int reps, double *cycles, double *instr);

void cyc_close(void);

/* 1 se `cpu` aparece numa lista no formato do sysfs ("0-3,5,7-9"). */
int cpulist_contains(const char *list, int cpu);

#endif
