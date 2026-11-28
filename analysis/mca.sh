#!/usr/bin/env bash
# mca.sh — compila um .c para assembly e roda llvm-mca nas regiões marcadas
# com MCA_BEGIN/MCA_END (analysis/mca_markers.h).
#
# Uso: analysis/mca.sh [-c gcc|clang] [-m CPU] [-r REGIÃO] [-x MNEM,...] [-- CFLAGS...] FILE.c
#   -c  compilador (padrão: clang)
#   -m  -mcpu do llvm-mca (padrão: alderlake)
#   -r  analisa só a região REGIÃO (1a ocorrência); padrão: todas
#   -x  falha se algum destes mnemônicos (sufixo AT&T b/w/l/q opcional)
#       faltar na(s) região(ões) analisada(s): checa que o compilador não
#       tirou o laço de dentro dos marcadores
#   --  CFLAGS de ISA; SUBSTITUEM o padrão
#       "-maes -mpclmul -mavx2 -mvaes -mvpclmulqdq" (v0 portátil: "-- FILE.c"
#       = sem flags de ISA; v1: "-- -maes -mpclmul -mavx2 FILE.c")
# Sempre usa: -O2 -DMCA_MARKERS -Iinclude -Isupport -Ianalysis -S.
#
# Saída: build/analysis/<arquivo>-<compilador>-<cpu>[-<região>].{s,txt}
#   .s   = exatamente o que o llvm-mca leu (sem .loc/.file, ver abaixo)
#   .txt = cabeçalho com a ressalva + relatório completo (timeline,
#          bottleneck analysis, resource pressure)
# e imprime um resumo por região (Block RThroughput, IPC, uOps/iter,
# portas mais pressionadas).
#
# RESSALVA: o LLVM não tem modelo de escalonamento do Redwood Cove (P-core
# do Core Ultra 5 125H). Usamos alderlake (Golden Cove) como aproximação
# mais próxima; -mcpu=meteorlake do LLVM 23 usa esse MESMO modelo (saída
# idêntica, conferido com cmp). Diferenças reais Redwood Cove vs Golden Cove
# (latências, portas, caches) não aparecem aqui: números são indicativos.
#
# gcc: a saída AT&T do gcc é aceita pelo llvm-mca, exceto as diretivas
# `.loc ... view` geradas com -g (erro "unassigned file number"). Por isso
# removemos .loc e .file N da saída de ambos os compiladores.
set -euo pipefail

usage() { sed -n '2,22p' "$0" | sed 's/^# \{0,1\}//'; exit 64; }

CC_SEL=clang
MCPU=alderlake
REGION=
EXPECT=
SAW_DD=0
while [ $# -gt 0 ]; do
    case $1 in
        -c|-m|-r|-x) [ $# -ge 2 ] || usage ;;&
        -c) CC_SEL=$2; shift 2 ;;
        -m) MCPU=$2; shift 2 ;;
        -r) REGION=$2; shift 2 ;;
        -x) EXPECT=$2; shift 2 ;;
        --) SAW_DD=1; shift; break ;;
        -*) usage ;;
        *) break ;;
    esac
done
[ $# -ge 1 ] || usage
SRC=${!#}                       # último argumento
EXTRA=("${@:1:$#-1}")
[ "$SAW_DD" -eq 1 ] || [ ${#EXTRA[@]} -eq 0 ] || usage
ISA=(-maes -mpclmul -mavx2 -mvaes -mvpclmulqdq)
[ "$SAW_DD" -eq 1 ] && ISA=("${EXTRA[@]}")   # "--" substitui o padrão (pode ficar vazio)

case $CC_SEL in gcc|clang) ;; *) echo "mca.sh: -c gcc|clang" >&2; exit 64 ;; esac
command -v "$CC_SEL" >/dev/null || { echo "mca.sh: $CC_SEL não encontrado" >&2; exit 1; }
command -v llvm-mca >/dev/null || { echo "mca.sh: llvm-mca não encontrado" >&2; exit 1; }
[ -f "$SRC" ] || { echo "mca.sh: $SRC não existe" >&2; exit 1; }

SRC=$(realpath "$SRC")
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(dirname "$HERE")
cd "$ROOT"

base=$(basename "$SRC" .c)
tag="$base-$CC_SEL-$MCPU${REGION:+-$REGION}"
OUT=build/analysis
mkdir -p "$OUT"
RAW=$(mktemp "$OUT/.raw.XXXXXX.s")
trap 'rm -f "$RAW"' EXIT

CFL=(-O2 -DMCA_MARKERS "${ISA[@]}" -Iinclude -Isupport -Ianalysis)
"$CC_SEL" "${CFL[@]}" -S -o "$RAW" "$SRC"

# remove .loc/.file N (ver cabeçalho)
sed -i -E '/^[[:space:]]*\.loc[[:space:]]/d; /^[[:space:]]*\.file[[:space:]]+[0-9]/d' "$RAW"

if [ -n "$REGION" ]; then
    python3 "$HERE/mcatool.py" keep "$RAW" "$REGION" > "$RAW.keep" || { rm -f "$RAW.keep"; exit 1; }
    mv "$RAW.keep" "$OUT/$tag.s"
else
    cp "$RAW" "$OUT/$tag.s"
fi

mapfile -t regions < <(python3 "$HERE/mcatool.py" list "$OUT/$tag.s")
if [ ${#regions[@]} -eq 0 ]; then
    echo "mca.sh: AVISO: nenhum marcador LLVM-MCA em $SRC (compilou com mca_markers.h?);" \
         "analisando o arquivo inteiro, o que raramente faz sentido" >&2
fi

MCA_OPTS=(-mtriple=x86_64-unknown-linux-gnu -mcpu="$MCPU"
          -timeline -timeline-max-iterations=3
          -bottleneck-analysis -resource-pressure)
{
    echo "# mca.sh — $(date -Iseconds)"
    echo "# fonte     : ${SRC#"$ROOT"/}"
    echo "# compilador: $("$CC_SEL" --version | head -n1)"
    echo "# CFLAGS    : ${CFL[*]}"
    echo "# llvm-mca  : $(llvm-mca --version | grep -m1 -o 'LLVM version [0-9.]*') ${MCA_OPTS[*]}"
    echo "# regiões   : ${regions[*]:-<nenhuma>}"
    echo "# RESSALVA  : LLVM não tem modelo do Redwood Cove (Core Ultra 5 125H, Meteor Lake)."
    echo "#             -mcpu=$MCPU; alderlake (Golden Cove) é a aproximação mais próxima e"
    echo "#             -mcpu=meteorlake usa o mesmo modelo no LLVM 23. Números indicativos."
    echo
    llvm-mca "${MCA_OPTS[@]}" "$OUT/$tag.s"
} > "$OUT/$tag.txt"

echo "== llvm-mca $base ($CC_SEL, -mcpu=$MCPU; proxy do Redwood Cove) -> $OUT/$tag.txt"
python3 "$HERE/mcatool.py" summary "$OUT/$tag.txt"

# integridade: nº de regiões no relatório e mnemônicos esperados
nrep=$(grep -c '^\[[0-9]*\] Code Region' "$OUT/$tag.txt" || true)
if [ ${#regions[@]} -gt 0 ] && [ "$nrep" -ne ${#regions[@]} ]; then
    echo "mca.sh: ERRO: ${#regions[@]} regiões no .s, $nrep no relatório" >&2
    exit 1
fi
if [ -n "$EXPECT" ]; then
    names=("${regions[@]}")
    [ -n "$REGION" ] && names=("$REGION")
    for r in "${names[@]}"; do
        body=$(python3 "$HERE/mcatool.py" extract "$OUT/$tag.s" "$r")
        IFS=, read -ra mns <<< "$EXPECT"
        for mn in "${mns[@]}"; do
            if ! grep -qE "^[[:space:]]+$mn[bwlq]?([[:space:]]|$)" <<< "$body"; then
                echo "mca.sh: ERRO: '$mn' ausente da região '$r' (compilador moveu o código?)" >&2
                exit 1
            fi
        done
    done
    echo "  checagem -x       : ok ($EXPECT)"
fi
