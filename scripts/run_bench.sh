#!/usr/bin/env bash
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
    echo "run_bench: WARNING: frequency not controlled (see the commands above);" \
         "cpb is still valid (PMU cycles), Gbps varies with frequency." >&2
else
    cat "$envf" >&2
fi

build/bench --cpu "$cpu" "$@" --out "$out"
echo "$out"
