#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'EOF'
perfstat.sh — `perf stat` pinned to one core with taskset, with
execution-port events (Core Ultra 5 125H P-core).

Usage: analysis/perfstat.sh [-C CPU] [-r N] [-e EVENTS] [-o FILE] -- CMD [ARGS...]
  -C  logical CPU (default: 3, a P-core). SMT siblings on this machine:
      (0,5) (1,2) (3,4) (6,7); P-cores = 0-7, 8-17 are E/LP-E. Keep the
      sibling idle during the measurement.
  -r  perf stat repetitions (default: 5; perf shows the variation)
  -e  extra events, comma separated (names from `perf list`)
  -o  write the perf output to this file (as well as the screen)
E.g.: analysis/perfstat.sh -- build/bench --impl v3 --size 16384

EOF
    exit 64
}

CPU=3
REPEAT=5
EXTRA=
OUTF=
while [ $# -gt 0 ]; do
    case $1 in
        -C|-r|-e|-o) [ $# -ge 2 ] || usage ;;&
        -C) CPU=$2; shift 2 ;;
        -r) REPEAT=$2; shift 2 ;;
        -e) EXTRA=$2; shift 2 ;;
        -o) OUTF=$2; shift 2 ;;
        --) shift; break ;;
        -*) usage ;;
        *) break ;;
    esac
done
[ $# -ge 1 ] || usage

if ! command -v perf >/dev/null; then
    cat >&2 <<'EOF'
perfstat.sh: `perf` not found. To install (Arch and derivatives):
    sudo pacman -S perf
Optional, to also measure the kernel: sudo sysctl kernel.perf_event_paranoid=1
(basic cpb/IPC do not need this: the benchmark reads the counters itself.)
EOF
    exit 2
fi
command -v taskset >/dev/null || { echo "perfstat.sh: taskset not found (util-linux)" >&2; exit 1; }

sysd=/sys/devices/system/cpu/cpu$CPU
[ -d "$sysd" ] || { echo "perfstat.sh: CPU $CPU does not exist" >&2; exit 1; }
PFX=; SFX=
if [ -r /sys/devices/cpu_core/cpus ]; then
    PFX=cpu_core
    pcores=$(cat /sys/devices/cpu_core/cpus)
    in_range=0
    IFS=, read -ra parts <<< "$pcores"
    for p in "${parts[@]}"; do
        lo=${p%-*}; hi=${p#*-}
        if [ "$CPU" -ge "$lo" ] && [ "$CPU" -le "$hi" ]; then in_range=1; fi
    done
    [ "$in_range" -eq 1 ] || echo "perfstat.sh: WARNING: CPU $CPU is not a P-core (cpu_core = $pcores)" >&2
fi
sib=$(cat "$sysd/topology/thread_siblings_list" 2>/dev/null || echo "?")
gov=$(cat "$sysd/cpufreq/scaling_governor" 2>/dev/null || echo "?")
nt=$(cat /sys/devices/system/cpu/intel_pstate/no_turbo 2>/dev/null || echo "?")
echo "== perfstat: CPU $CPU (SMT siblings: $sib), governor=$gov, no_turbo=$nt" >&2
[ "$gov" = performance ] || echo "perfstat.sh: WARNING: governor=$gov (use performance)" >&2
[ "$nt" = 1 ] || echo "perfstat.sh: WARNING: turbo on (no_turbo=$nt): cycles ok, ns vary" >&2

paranoid=$(cat /proc/sys/kernel/perf_event_paranoid 2>/dev/null || echo 2)
[ "$paranoid" -ge 2 ] && SFX=u

ev_name() {
    if [ -n "$PFX" ]; then echo "$PFX/$1/$SFX"; else echo "$1${SFX:+:$SFX}"; fi
}

CANDS=(cycles instructions branch-misses uops_issued.any
       uops_dispatched.port_0 uops_dispatched.port_1 uops_dispatched.port_2_3_10
       uops_dispatched.port_4_9 uops_dispatched.port_5_11 uops_dispatched.port_6
       uops_dispatched.port_7_8)
if [ -n "$EXTRA" ]; then IFS=, read -ra ex <<< "$EXTRA"; CANDS+=("${ex[@]}"); fi

EVS=()
for e in "${CANDS[@]}"; do
    ev=$(ev_name "$e")
    if out=$(taskset -c "$CPU" perf stat -x, -e "$ev" -- true 2>&1) \
       && ! grep -qiE 'not supported|syntax error|unknown|invalid' <<< "$out"; then
        EVS+=("$ev")
    else
        echo "perfstat.sh: WARNING: event '$e' unavailable, dropped" >&2
    fi
done
[ ${#EVS[@]} -gt 0 ] || { echo "perfstat.sh: no usable event" >&2; exit 1; }

evlist=$(IFS=,; echo "${EVS[*]}")
args=(stat -r "$REPEAT" -e "$evlist")
[ -n "$OUTF" ] && args+=(-o "$OUTF")
echo "== taskset -c $CPU perf ${args[*]} -- $*" >&2
taskset -c "$CPU" perf "${args[@]}" -- "$@"
[ -n "$OUTF" ] && cat "$OUTF"
exit 0
