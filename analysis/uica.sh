#!/usr/bin/env bash
# uica.sh — roda o uiCA (https://github.com/andreas-abel/uiCA) na região
# MCA_BEGIN/MCA_END de um .c (ou de um .s já gerado, p.ex. pelo mca.sh).
#
# Uso: analysis/uica.sh [-c gcc|clang] [-r REGIÃO] [-a ARCH] [-E] [-- CFLAGS...] FILE.c|FILE.s
#   -c  compilador, se FILE.c (padrão: clang)
#   -r  região (padrão: a primeira do arquivo)
#   -a  -arch do uiCA (padrão: TGL)
#   -E  só extrai e monta a região (não precisa do uiCA)
#   --  CFLAGS de ISA, como no mca.sh (substituem o padrão)
#
# Passos: compila (-O2 -DMCA_MARKERS) -> extrai o corpo da região
# (mcatool.py extract: sem diretivas/comentários; rótulos de fora viram
# stubs) -> monta com `as` num ELF .o -> uiCA.py arquivo.o -arch ARCH.
# Saída: build/analysis/<arquivo>-<compilador>-<região>.uica.{s,o,dis}
#
# Usa $UICA, ou uiCA/uiCA.py na raiz do projeto. Sem nenhum, imprime como instalar e sai
# com 2 (a extração/montagem roda mesmo assim, ou só ela com -E).
#
# RESSALVA: o uiCA não tem modelo do Redwood Cove nem do Golden Cove; os mais
# novos são TGL (Willow Cove) e RKL (Cypress Cove), ambos com VAES e
# VPCLMULQDQ. TGL é o padrão: duas gerações antes do Redwood Cove, então os
# números são indicativos. Pelo README do uiCA: a entrada é um objeto/binário; se a última instrução for um
# desvio, o código é tratado como laço, senão como corpo desenrolado — o
# caso aqui, pois os marcadores ficam dentro do laço (throughput em regime).
#
# NÃO TESTADO de ponta a ponta: o uiCA não está instalado nesta máquina. A
# extração e a montagem são testadas (make analysis-selftest).
set -euo pipefail

usage() { sed -n '2,19p' "$0" | sed 's/^# \{0,1\}//'; exit 64; }

install_hint() {
    cat >&2 <<'EOF'
uica.sh: uiCA não encontrado (defina UICA=/caminho/para/uiCA.py).
Para instalar (fora do projeto; o setup compila o Intel XED, precisa de git,
python3 e um compilador C):
    git clone https://github.com/andreas-abel/uiCA.git ~/src/uiCA
    cd ~/src/uiCA && ./setup.sh
    export UICA=~/src/uiCA/uiCA.py
Depois: analysis/uica.sh analysis/demo_kernel.c
EOF
}

CC_SEL=clang
REGION=
ARCH=TGL
ONLY_EXTRACT=0
SAW_DD=0
while [ $# -gt 0 ]; do
    case $1 in
        -c|-r|-a) [ $# -ge 2 ] || usage ;;&
        -c) CC_SEL=$2; shift 2 ;;
        -r) REGION=$2; shift 2 ;;
        -a) ARCH=$2; shift 2 ;;
        -E) ONLY_EXTRACT=1; shift ;;
        --) SAW_DD=1; shift; break ;;
        -*) usage ;;
        *) break ;;
    esac
done
[ $# -ge 1 ] || usage
SRC=${!#}
EXTRA=("${@:1:$#-1}")
[ "$SAW_DD" -eq 1 ] || [ ${#EXTRA[@]} -eq 0 ] || usage
ISA=(-maes -mpclmul -mavx2 -mvaes -mvpclmulqdq)
[ "$SAW_DD" -eq 1 ] && ISA=("${EXTRA[@]}")

[ -f "$SRC" ] || { echo "uica.sh: $SRC não existe" >&2; exit 1; }
SRC=$(realpath "$SRC")
[ -n "${UICA:-}" ] && UICA=$(realpath -m "$UICA")   # antes do cd: UICA relativo
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(dirname "$HERE")
[ -z "${UICA:-}" ] && [ -f "$ROOT/uiCA/uiCA.py" ] && UICA=$ROOT/uiCA/uiCA.py
cd "$ROOT"
OUT=build/analysis
mkdir -p "$OUT"

case $SRC in
    *.s|*.S)
        ASM=$SRC; base=$(basename "$SRC"); base=${base%.*}; ccname=asm ;;
    *.c)
        case $CC_SEL in gcc|clang) ;; *) echo "uica.sh: -c gcc|clang" >&2; exit 64 ;; esac
        base=$(basename "$SRC" .c); ccname=$CC_SEL
        ASM=$OUT/$base-$CC_SEL.uica-full.s
        "$CC_SEL" -O2 -DMCA_MARKERS "${ISA[@]}" -Iinclude -Isupport -Ianalysis -S -o "$ASM" "$SRC" ;;
    *) echo "uica.sh: esperava .c ou .s" >&2; exit 64 ;;
esac

if [ -z "$REGION" ]; then
    REGION=$(python3 "$HERE/mcatool.py" list "$ASM" | head -n1)
    [ -n "$REGION" ] || { echo "uica.sh: nenhuma região LLVM-MCA em $ASM" >&2; exit 1; }
fi

stem=$OUT/$base-$ccname-$REGION.uica
python3 "$HERE/mcatool.py" extract "$ASM" "$REGION" > "$stem.s.tmp" \
    || { rm -f "$stem.s.tmp"; exit 1; }
mv "$stem.s.tmp" "$stem.s"
as --64 -o "$stem.o" "$stem.s"
objdump -d --no-show-raw-insn "$stem.o" > "$stem.dis"
ninstr=$(grep -cE '^[[:space:]]+[0-9a-f]+:' "$stem.dis" || true)
echo "== região '$REGION': $ninstr instruções -> $stem.{s,o,dis}"

[ "$ONLY_EXTRACT" -eq 1 ] && exit 0

if [ -z "${UICA:-}" ] || [ ! -f "$UICA" ]; then
    install_hint
    exit 2
fi

if ! python3 "$UICA" -h 2>&1 | grep -q -- "$ARCH"; then
    echo "uica.sh: AVISO: '$ARCH' não aparece em 'uiCA.py -h'; confira as arquiteturas" >&2
fi
echo "== uiCA -arch $ARCH (proxy do Redwood Cove; ver ressalva no cabeçalho)"
# uiCA imprime throughput (ciclos/iteração) e uso de portas por instrução.
(cd "$(dirname "$UICA")" && python3 "$UICA" "$ROOT/$stem.o" -arch "$ARCH") \
    | tee "$stem.txt"
