#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'EOF'
Full measurement campaign ("Measurements and analysis" stage of the proposal).
Writes everything to results/campaign-<date>/ and runs analysis/report.py at the end.

usage: scripts/run_campaign.sh [-R RUNS] [-q]
  -R  runs of the main benchmark (default 3), to check the variation
      between executions
  -q  quick (tests the script): 1 run, 101 samples, no perf
  $BENCH_CPU selects the CPU (default 3). Its SMT sibling must stay idle.

EOF
}

root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
cpu=${BENCH_CPU:-3}
R=3
quick=0
while getopts R:q o; do
    case $o in
        R) R=$OPTARG ;;
        q) quick=1; R=1 ;;
        *) usage; exit 2 ;;
    esac
done

samples=()
[ $quick -eq 1 ] && samples=(--samples 101 --warmup-ms 20)
sizes=64,128,256,512,1024,1500,2048,4096,8192,16384
out=results/campaign-$(date +%Y%m%d-%H%M%S)
mkdir -p "$out"
log() { echo "== $(date +%T) $*" | tee -a "$out/campaign.log" >&2; }

log "environment"
scripts/bench_env.sh --cpu "$cpu" --check >"$out/env.txt" 2>&1 \
    || log "WARNING: frequency not controlled (see $out/env.txt); cpb is valid, Gbps is not"
uname -a >>"$out/env.txt"
{ gcc --version | head -1; clang --version | head -1; openssl version; } >>"$out/env.txt"

log "build and tests (gcc -O2)"
make -j8 >/dev/null
make test >"$out/test.txt" 2>&1 || { log "make test FAILED (see $out/test.txt)"; exit 1; }

log "alternative builds"
CFLAGS="-O3 -g -Wall -Wextra -std=gnu11" make BUILD=build-gcc-O3 -j8 \
    build-gcc-O3/bench build-gcc-O3/breakdown build-gcc-O3/difftest build-gcc-O3/kat >/dev/null
make BUILD=build-clang CC=clang -j8 \
    build-clang/bench build-clang/breakdown build-clang/difftest build-clang/kat >/dev/null
for b in build-gcc-O3 build-clang; do
    { $b/kat && $b/difftest; } >"$out/test-$b.txt" 2>&1 \
        || { log "kat/difftest FAILED on $b (see $out/test-$b.txt)"; exit 1; }
done

for r in $(seq 1 "$R"); do
    log "main bench, run $r of $R"
    build/bench --cpu "$cpu" --sizes "$sizes" "${samples[@]}" \
        --out "$out/bench-gcc-O2-r$r.csv" 2>>"$out/campaign.log"
done

for b in gcc-O3 clang; do
    log "bench v1..v3 on $b"
    build-$b/bench --cpu "$cpu" --impl v1 --impl v2 --impl v3 --sizes "$sizes" "${samples[@]}" \
        --out "$out/bench-$b-r1.csv" 2>>"$out/campaign.log"
done

for b in gcc-O2 gcc-O3 clang; do
    d=build; [ $b = gcc-O2 ] || d=build-$b
    log "breakdown on $b"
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
            analysis/perfstat.sh -C "$cpu" -r 3 -o "$out/perfbase-$tag-$n.txt" -- \
                $d/bench --cpu "$cpu" --impl "$impl" --op seal --sizes "$n" --samples 11 \
                --warmup-ms 0 >/dev/null 2>>"$out/campaign.log"
        done
    done
fi

log "report"
.venv/bin/python analysis/report.py "$out" || log "report.py failed (data kept in $out)"
log "done: $out"
echo "$out"
