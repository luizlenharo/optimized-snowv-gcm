#!/usr/bin/env bash
# perfstat.sh — `perf stat` fixado num núcleo com taskset, com eventos de
# portas de execução (P-core do Core Ultra 5 125H).
#
# Uso: analysis/perfstat.sh [-C CPU] [-r N] [-e EVENTOS] [-o ARQ] -- CMD [ARGS...]
#   -C  CPU lógica (padrão: 3, um P-core). Irmãos SMT nesta máquina:
#       (0,5) (1,2) (3,4) (6,7); P-cores = 0-7, 8-17 são E/LP-E. Deixe o irmão
#       ocioso durante a medida.
#   -r  repetições do perf stat (padrão: 5; perf mostra a variação)
#   -e  eventos extras, separados por vírgula (nomes do `perf list`)
#   -o  grava a saída do perf nesse arquivo (além da tela)
# Ex.: analysis/perfstat.sh -- build/bench --impl v3 --size 16384
#
# Eventos (kernel híbrido: os do P-core vão como cpu_core/EV/):
#   cycles, instructions, branch-misses, uops_issued.any e
#   uops_dispatched.port_{0,1,2_3_10,4_9,5_11,6,7_8}.
# Os nomes de porta são os do Golden Cove; é ESPERADO que o Redwood Cove
# (perf: arch meteorlake) use os mesmos, mas não foi conferido (perf não está
# instalado aqui). Por isso cada evento é testado antes e os que o perf não
# conhece são descartados com aviso. São mais eventos que contadores gerais
# (8 por núcleo): o perf multiplexa e escala; o "%" na última coluna mostra
# a fração do tempo em que cada um foi contado.
#
# Observação: o binário de benchmark (outro componente) já lê ciclos e
# instruções por perf_event_open; cpb e IPC básicos NÃO dependem deste script.
# Ele serve para a distribuição por portas e uops.
#
# perf_event_paranoid >= 2 (padrão aqui): só se mede espaço de usuário, então
# os eventos recebem o modificador :u.
set -euo pipefail

usage() { sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 64; }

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
perfstat.sh: `perf` não encontrado. Para instalar (Arch e derivadas):
    sudo pacman -S perf
Opcional, para medir também o kernel: sudo sysctl kernel.perf_event_paranoid=1
(cpb/IPC básicos não precisam disso: o benchmark lê os contadores sozinho.)
EOF
    exit 2
fi
command -v taskset >/dev/null || { echo "perfstat.sh: taskset não encontrado (util-linux)" >&2; exit 1; }

# --- sanidade da CPU escolhida
sysd=/sys/devices/system/cpu/cpu$CPU
[ -d "$sysd" ] || { echo "perfstat.sh: CPU $CPU não existe" >&2; exit 1; }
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
    [ "$in_range" -eq 1 ] || echo "perfstat.sh: AVISO: CPU $CPU não é P-core (cpu_core = $pcores)" >&2
fi
sib=$(cat "$sysd/topology/thread_siblings_list" 2>/dev/null || echo "?")
gov=$(cat "$sysd/cpufreq/scaling_governor" 2>/dev/null || echo "?")
nt=$(cat /sys/devices/system/cpu/intel_pstate/no_turbo 2>/dev/null || echo "?")
echo "== perfstat: CPU $CPU (irmãos SMT: $sib), governor=$gov, no_turbo=$nt" >&2
[ "$gov" = performance ] || echo "perfstat.sh: AVISO: governor=$gov (use performance)" >&2
[ "$nt" = 1 ] || echo "perfstat.sh: AVISO: turbo ligado (no_turbo=$nt): ciclos ok, ns variam" >&2

paranoid=$(cat /proc/sys/kernel/perf_event_paranoid 2>/dev/null || echo 2)
[ "$paranoid" -ge 2 ] && SFX=u

ev_name() {   # nome -> sintaxe do perf para o P-core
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
        echo "perfstat.sh: AVISO: evento '$e' indisponível, descartado" >&2
    fi
done
[ ${#EVS[@]} -gt 0 ] || { echo "perfstat.sh: nenhum evento utilizável" >&2; exit 1; }

evlist=$(IFS=,; echo "${EVS[*]}")
args=(stat -r "$REPEAT" -e "$evlist")
[ -n "$OUTF" ] && args+=(-o "$OUTF")
echo "== taskset -c $CPU perf ${args[*]} -- $*" >&2
taskset -c "$CPU" perf "${args[@]}" -- "$@"
[ -n "$OUTF" ] && cat "$OUTF"
exit 0
