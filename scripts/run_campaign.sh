#!/usr/bin/env bash
# Campanha de medição completa (etapa "Medições e análise" da proposta).
# Grava tudo em results/campaign-<data>/ e no fim roda analysis/report.py.
#
# uso: scripts/run_campaign.sh [-R RODADAS] [-q]
#   -R  rodadas do benchmark principal (padrão 3), para conferir a
#       variação entre execuções
#   -q  rápido (testa o script): 1 rodada, 101 amostras, sem perf
#   $BENCH_CPU escolhe a CPU (padrão 3). A irmã SMT deve ficar ociosa.
#
# Etapas:
#   1. ambiente (scripts/bench_env.sh), build e `make test` (aborta se falhar);
#   2. builds alternativos das mesmas fontes: gcc -O3 e clang -O2
#      (build-gcc-O3/, build-clang/); o padrão do projeto é gcc -O2;
#   3. benchmark principal (gcc -O2): todas as implementações, seal/open/
#      keystream, 64 B..16 KB + 1500 B (resto < 8 blocos na v3), R rodadas;
#   4. benchmark das versões v1..v3 nos builds alternativos (1 rodada);
#   5. build/breakdown (custo fixo por pacote) nos três builds;
#   6. perf stat com portas de execução, seal a 256 B e 16 KB, mais uma
#      linha de base sem o laço medido (subtraída pelo report.py).
#
# Não altera governor/turbo: só avisa (ver scripts/bench_env.sh).
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
cpu=${BENCH_CPU:-3}
R=3
quick=0
while getopts R:q o; do
    case $o in
        R) R=$OPTARG ;;
        q) quick=1; R=1 ;;
        *) sed -n '2,10p' "$0"; exit 2 ;;
    esac
done

samples=()
[ $quick -eq 1 ] && samples=(--samples 101 --warmup-ms 20)
sizes=64,128,256,512,1024,1500,2048,4096,8192,16384
out=results/campaign-$(date +%Y%m%d-%H%M%S)
mkdir -p "$out"
log() { echo "== $(date +%T) $*" | tee -a "$out/campaign.log" >&2; }

log "ambiente"
scripts/bench_env.sh --cpu "$cpu" --check >"$out/env.txt" 2>&1 \
    || log "AVISO: frequência não controlada (ver $out/env.txt); cpb vale, Gbps não"
uname -a >>"$out/env.txt"
{ gcc --version | head -1; clang --version | head -1; openssl version; } >>"$out/env.txt"

log "build e testes (gcc -O2)"
make -j8 >/dev/null
make test >"$out/test.txt" 2>&1 || { log "make test FALHOU (ver $out/test.txt)"; exit 1; }

log "builds alternativos"
CFLAGS="-O3 -g -Wall -Wextra -std=gnu11" make BUILD=build-gcc-O3 -j8 \
    build-gcc-O3/bench build-gcc-O3/breakdown build-gcc-O3/difftest build-gcc-O3/kat >/dev/null
make BUILD=build-clang CC=clang -j8 \
    build-clang/bench build-clang/breakdown build-clang/difftest build-clang/kat >/dev/null
for b in build-gcc-O3 build-clang; do
    { $b/kat && $b/difftest; } >"$out/test-$b.txt" 2>&1 \
        || { log "kat/difftest FALHOU em $b (ver $out/test-$b.txt)"; exit 1; }
done

for r in $(seq 1 "$R"); do
    log "bench principal, rodada $r de $R"
    build/bench --cpu "$cpu" --sizes "$sizes" "${samples[@]}" \
        --out "$out/bench-gcc-O2-r$r.csv" 2>>"$out/campaign.log"
done

for b in gcc-O3 clang; do
    log "bench v1..v3 em $b"
    build-$b/bench --cpu "$cpu" --impl v1 --impl v2 --impl v3 --sizes "$sizes" "${samples[@]}" \
        --out "$out/bench-$b-r1.csv" 2>>"$out/campaign.log"
done

for b in gcc-O2 gcc-O3 clang; do
    d=build; [ $b = gcc-O2 ] || d=build-$b
    log "breakdown em $b"
    if [ $quick -eq 1 ]; then
        $d/breakdown --cpu "$cpu" --samples 101 --warmup-ms 20 --out "$out/breakdown-$b.csv" 2>>"$out/campaign.log"
    else
        $d/breakdown --cpu "$cpu" --out "$out/breakdown-$b.csv" 2>>"$out/campaign.log"
    fi
done

if [ $quick -eq 0 ]; then
    for spec in build:v1 build:v2 build:v3 build-gcc-O3:v3 build:ossl-aes256gcm build:ossl-chacha20poly1305; do
        d=${spec%%:*}; impl=${spec#*:}
        tag=$impl; [ "$d" = build ] || tag=$impl@${d#build-}
        for n in 256 16384; do
            log "perf stat $tag seal $n B"
            analysis/perfstat.sh -C "$cpu" -r 3 -o "$out/perf-$tag-$n.txt" -- \
                $d/bench --cpu "$cpu" --impl "$impl" --op seal --sizes "$n" --samples 3001 \
                >/dev/null 2>>"$out/campaign.log"
            # linha de base (calibração e conferência sem o laço medido); o
            # report.py subtrai perfbase-* de perf-*
            analysis/perfstat.sh -C "$cpu" -r 3 -o "$out/perfbase-$tag-$n.txt" -- \
                $d/bench --cpu "$cpu" --impl "$impl" --op seal --sizes "$n" --samples 11 \
                --warmup-ms 0 >/dev/null 2>>"$out/campaign.log"
        done
    done
fi

log "relatório"
.venv/bin/python analysis/report.py "$out" || log "report.py falhou (dados ficam em $out)"
log "fim: $out"
echo "$out"
