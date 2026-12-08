#!/usr/bin/env bash
set -u

usage() {
    cat <<'EOF'
Report of the measurement environment (READ ONLY).

usage: scripts/bench_env.sh [--cpu N] [--check]
  --cpu N   target CPU of the benchmark (default 3, or $BENCH_CPU)
  --check   exit with 1 if the target CPU governor != performance or turbo
            is on (no_turbo = 0), so the run script can warn

Nothing here changes the system: the root commands to lock the frequency and
to restore the current state are only PRINTED.
EOF
}

cpu=${BENCH_CPU:-3}
check=0
while [ $# -gt 0 ]; do
    case $1 in
        --cpu) cpu=$2; shift 2 ;;
        --check) check=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "bench_env: unknown option: $1" >&2; exit 2 ;;
    esac
done

sys=/sys/devices/system/cpu
c=$sys/cpu$cpu
rd() { cat "$1" 2>/dev/null || echo n/a; }

if [ ! -d "$c" ]; then
    echo "bench_env: cpu $cpu does not exist" >&2
    exit 2
fi

gov=$(rd "$c/cpufreq/scaling_governor")
epp=$(rd "$c/cpufreq/energy_performance_preference")
noturbo=$(rd "$sys/intel_pstate/no_turbo")
fmin=$(rd "$c/cpufreq/scaling_min_freq")
fmax=$(rd "$c/cpufreq/scaling_max_freq")
pcores=$(rd /sys/devices/cpu_core/cpus)
ecores=$(rd /sys/devices/cpu_atom/cpus)
sib=$(rd "$c/topology/thread_siblings_list")

echo "== benchmark environment (target cpu: $cpu) =="
echo "cpu_model:            $(sed -n 's/^model name[[:space:]]*: //p' /proc/cpuinfo | head -1)"
echo "kernel:               $(uname -r)"
echo "frequency driver:     $(rd "$c/cpufreq/scaling_driver") ($(rd "$sys/intel_pstate/status"))"
echo "no_turbo:             $noturbo  (0 = turbo ON)"
echo "P-cores (cpu_core):   $pcores"
echo "E-cores (cpu_atom):   $ecores"
echo "SMT siblings of cpu $cpu: $sib"
echo "perf_event_paranoid:  $(rd /proc/sys/kernel/perf_event_paranoid)"
echo "load average:         $(rd /proc/loadavg)"
echo
echo "-- cpu $cpu --"
echo "governor:             $gov"
echo "EPP:                  $epp"
echo "current freq (kHz):   $(rd "$c/cpufreq/scaling_cur_freq")"
echo "scaling min/max:      $fmin / $fmax"
echo "hardware min/max:     $(rd "$c/cpufreq/cpuinfo_min_freq") / $(rd "$c/cpufreq/cpuinfo_max_freq")"
echo "base_frequency:       $(rd "$c/cpufreq/base_frequency")"
echo
echo "-- governor / EPP per CPU --"
for d in "$sys"/cpu[0-9]*; do
    n=${d##*/cpu}
    printf '  cpu%-3s %-12s %-22s %s kHz\n' "$n" "$(rd "$d/cpufreq/scaling_governor")" \
        "$(rd "$d/cpufreq/energy_performance_preference")" "$(rd "$d/cpufreq/scaling_cur_freq")"
done | sort -V
echo
echo "-- most active processes (should be idle during measurement) --"
ps -eo pid,psr,pcpu,comm --sort=-pcpu 2>/dev/null | head -6

others=$(for x in $(echo "$sib" | tr ',' ' '); do
    case $x in *-*) seq "${x%-*}" "${x#*-}" ;; *) echo "$x" ;; esac
done | grep -vx "$cpu" | tr '\n' ' ')

cat <<EOF

-- root commands for publication-grade measurement (NOT executed) --
# A) performance governor + performance EPP + turbo off (stable frequency;
#    without turbo the P-core stays close to base_frequency):
echo performance | sudo tee $sys/cpu*/cpufreq/scaling_governor
echo performance | sudo tee $sys/cpu*/cpufreq/energy_performance_preference
echo 1 | sudo tee $sys/intel_pstate/no_turbo
# B) alternative: lock only cpu $cpu at a sustainable fixed frequency F (kHz),
#    e.g. F=3000000, with min = max:
echo F | sudo tee $c/cpufreq/scaling_max_freq
echo F | sudo tee $c/cpufreq/scaling_min_freq
# C) optional: take the SMT sibling(s) of cpu $cpu offline: ${others:-none}
EOF
for x in $others; do echo "echo 0 | sudo tee $sys/cpu$x/online"; done
cat <<EOF

-- to restore the CURRENT state afterwards --
echo $gov | sudo tee $sys/cpu*/cpufreq/scaling_governor
echo $epp | sudo tee $sys/cpu*/cpufreq/energy_performance_preference
echo $noturbo | sudo tee $sys/intel_pstate/no_turbo
echo $fmin | sudo tee $c/cpufreq/scaling_min_freq
echo $fmax | sudo tee $c/cpufreq/scaling_max_freq
EOF
for x in $others; do echo "echo 1 | sudo tee $sys/cpu$x/online"; done
echo "# (governor/EPP restored above with the value of cpu $cpu; if they differed per CPU, see the table)"

if [ $check -eq 1 ]; then
    bad=
    [ "$gov" != performance ] && bad="$bad governor=$gov"
    [ "$noturbo" = 0 ] && bad="$bad turbo-on"
    if [ -n "$bad" ]; then
        echo
        echo "bench_env --check: environment NOT controlled:$bad" >&2
        exit 1
    fi
    echo "bench_env --check: ok"
fi
exit 0
