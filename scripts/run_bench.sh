#!/usr/bin/env bash
# Compila e roda o benchmark completo, gravando results/bench-<data>.csv
# (e o relatório do ambiente em results/bench-<data>.env.txt).
#
# uso: scripts/run_bench.sh [opções extras do build/bench]
#   $BENCH_CPU escolhe a CPU (padrão 3), repassada ao bench e ao bench_env.sh.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
cpu=${BENCH_CPU:-3}

make --no-print-directory build/bench >&2
mkdir -p results
ts=$(date +%Y%m%d-%H%M%S)
out=results/bench-$ts.csv
envf=results/bench-$ts.env.txt

if ! scripts/bench_env.sh --cpu "$cpu" --check >"$envf" 2>&1; then
    cat "$envf" >&2
    echo "run_bench: AVISO: frequência não controlada (veja os comandos acima);" \
         "cpb continua válido (ciclos da PMU), Gbps varia com a frequência." >&2
else
    cat "$envf" >&2
fi

build/bench --cpu "$cpu" "$@" --out "$out"
echo "$out"
