#!/usr/bin/env bash
# Relatório do ambiente de medição (SOMENTE LEITURA).
#
# uso: scripts/bench_env.sh [--cpu N] [--check]
#   --cpu N   CPU alvo do benchmark (padrão 3, ou $BENCH_CPU)
#   --check   sai com 1 se o governor da CPU alvo != performance ou se o turbo
#             está ligado (no_turbo = 0), para o script de execução avisar
#
# Nada aqui altera o sistema: os comandos de root para fixar a frequência e
# para restaurar o estado atual são apenas IMPRESSOS.
set -u

cpu=${BENCH_CPU:-3}
check=0
while [ $# -gt 0 ]; do
    case $1 in
        --cpu) cpu=$2; shift 2 ;;
        --check) check=1; shift ;;
        -h|--help) sed -n '2,11p' "$0"; exit 0 ;;
        *) echo "bench_env: opção desconhecida: $1" >&2; exit 2 ;;
    esac
done

sys=/sys/devices/system/cpu
c=$sys/cpu$cpu
rd() { cat "$1" 2>/dev/null || echo n/a; }

if [ ! -d "$c" ]; then
    echo "bench_env: cpu $cpu não existe" >&2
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

echo "== ambiente de benchmark (cpu alvo: $cpu) =="
echo "cpu_model:            $(sed -n 's/^model name[[:space:]]*: //p' /proc/cpuinfo | head -1)"
echo "kernel:               $(uname -r)"
echo "driver de frequência: $(rd "$c/cpufreq/scaling_driver") ($(rd "$sys/intel_pstate/status"))"
echo "no_turbo:             $noturbo  (0 = turbo LIGADO)"
echo "P-cores (cpu_core):   $pcores"
echo "E-cores (cpu_atom):   $ecores"
echo "irmãos SMT da cpu $cpu: $sib"
echo "perf_event_paranoid:  $(rd /proc/sys/kernel/perf_event_paranoid)"
echo "load average:         $(rd /proc/loadavg)"
echo
echo "-- cpu $cpu --"
echo "governor:             $gov"
echo "EPP:                  $epp"
echo "freq atual (kHz):     $(rd "$c/cpufreq/scaling_cur_freq")"
echo "scaling min/max:      $fmin / $fmax"
echo "hardware min/max:     $(rd "$c/cpufreq/cpuinfo_min_freq") / $(rd "$c/cpufreq/cpuinfo_max_freq")"
echo "base_frequency:       $(rd "$c/cpufreq/base_frequency")"
echo
echo "-- governor / EPP por CPU --"
for d in "$sys"/cpu[0-9]*; do
    n=${d##*/cpu}
    printf '  cpu%-3s %-12s %-22s %s kHz\n' "$n" "$(rd "$d/cpufreq/scaling_governor")" \
        "$(rd "$d/cpufreq/energy_performance_preference")" "$(rd "$d/cpufreq/scaling_cur_freq")"
done | sort -V
echo
echo "-- processos mais ativos (devem estar ociosos durante a medição) --"
ps -eo pid,psr,pcpu,comm --sort=-pcpu 2>/dev/null | head -6

others=$(for x in $(echo "$sib" | tr ',' ' '); do
    case $x in *-*) seq "${x%-*}" "${x#*-}" ;; *) echo "$x" ;; esac
done | grep -vx "$cpu" | tr '\n' ' ')

cat <<EOF

-- comandos de root para medição de publicação (NÃO executados) --
# A) governor performance + EPP performance + turbo desligado (frequência estável;
#    sem turbo o P-core fica perto de base_frequency):
echo performance | sudo tee $sys/cpu*/cpufreq/scaling_governor
echo performance | sudo tee $sys/cpu*/cpufreq/energy_performance_preference
echo 1 | sudo tee $sys/intel_pstate/no_turbo
# B) alternativa: travar só a cpu $cpu numa frequência fixa F (kHz) sustentável,
#    ex. F=3000000, com min = max:
echo F | sudo tee $c/cpufreq/scaling_max_freq
echo F | sudo tee $c/cpufreq/scaling_min_freq
# C) opcional: desligar o(s) irmão(s) SMT da cpu $cpu: ${others:-nenhum}
EOF
for x in $others; do echo "echo 0 | sudo tee $sys/cpu$x/online"; done
cat <<EOF

-- para restaurar o estado ATUAL depois --
echo $gov | sudo tee $sys/cpu*/cpufreq/scaling_governor
echo $epp | sudo tee $sys/cpu*/cpufreq/energy_performance_preference
echo $noturbo | sudo tee $sys/intel_pstate/no_turbo
echo $fmin | sudo tee $c/cpufreq/scaling_min_freq
echo $fmax | sudo tee $c/cpufreq/scaling_max_freq
EOF
for x in $others; do echo "echo 1 | sudo tee $sys/cpu$x/online"; done
echo "# (governor/EPP restaurados acima com o valor da cpu $cpu; se diferiam por CPU, veja a tabela)"

if [ $check -eq 1 ]; then
    bad=
    [ "$gov" != performance ] && bad="$bad governor=$gov"
    [ "$noturbo" = 0 ] && bad="$bad turbo-ligado"
    if [ -n "$bad" ]; then
        echo
        echo "bench_env --check: ambiente NÃO controlado:$bad" >&2
        exit 1
    fi
    echo "bench_env --check: ok"
fi
exit 0
