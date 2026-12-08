#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'EOF'
uica.sh — runs uiCA (https://github.com/andreas-abel/uiCA) on the
MCA_BEGIN/MCA_END region of a .c file (or of an existing .s, e.g. from mca.sh).

Usage: analysis/uica.sh [-c gcc|clang] [-r REGION] [-a ARCH] [-E] [-- CFLAGS...] FILE.c|FILE.s
  -c  compiler, for FILE.c (default: clang)
  -r  region (default: the first one in the file)
  -a  uiCA -arch (default: TGL)
  -E  only extract and assemble the region (does not need uiCA)
  --  ISA CFLAGS, as in mca.sh (they replace the default)

Steps: compile (-O2 -DMCA_MARKERS) -> extract the region body
(mcatool.py extract: no directives/comments; outside labels become
stubs) -> assemble with `as` into an ELF .o -> uiCA.py file.o -arch ARCH.
Output: build/analysis/<file>-<compiler>-<region>.uica.{s,o,dis}

Uses $UICA, or uiCA/uiCA.py at the project root. Without either, prints how to
install it and exits with 2 (extraction/assembly still runs, or only that with -E).

EOF
    exit 64
}

install_hint() {
    cat >&2 <<'EOF'
uica.sh: uiCA not found (set UICA=/path/to/uiCA.py).
To install (outside the project; setup builds Intel XED and needs git,
python3 and a C compiler):
    git clone https://github.com/andreas-abel/uiCA.git ~/src/uiCA
    cd ~/src/uiCA && ./setup.sh
    export UICA=~/src/uiCA/uiCA.py
Then: analysis/uica.sh analysis/demo_kernel.c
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

[ -f "$SRC" ] || { echo "uica.sh: $SRC does not exist" >&2; exit 1; }
SRC=$(realpath "$SRC")
[ -n "${UICA:-}" ] && UICA=$(realpath -m "$UICA")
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
    *) echo "uica.sh: expected .c or .s" >&2; exit 64 ;;
esac

if [ -z "$REGION" ]; then
    REGION=$(python3 "$HERE/mcatool.py" list "$ASM" | head -n1)
    [ -n "$REGION" ] || { echo "uica.sh: no LLVM-MCA region in $ASM" >&2; exit 1; }
fi

stem=$OUT/$base-$ccname-$REGION.uica
python3 "$HERE/mcatool.py" extract "$ASM" "$REGION" > "$stem.s.tmp" \
    || { rm -f "$stem.s.tmp"; exit 1; }
mv "$stem.s.tmp" "$stem.s"
as --64 -o "$stem.o" "$stem.s"
objdump -d --no-show-raw-insn "$stem.o" > "$stem.dis"
ninstr=$(grep -cE '^[[:space:]]+[0-9a-f]+:' "$stem.dis" || true)
echo "== region '$REGION': $ninstr instructions -> $stem.{s,o,dis}"

[ "$ONLY_EXTRACT" -eq 1 ] && exit 0

if [ -z "${UICA:-}" ] || [ ! -f "$UICA" ]; then
    install_hint
    exit 2
fi

if ! python3 "$UICA" -h 2>&1 | grep -q -- "$ARCH"; then
    echo "uica.sh: WARNING: '$ARCH' does not appear in 'uiCA.py -h'; check the architectures" >&2
fi
echo "== uiCA -arch $ARCH (Redwood Cove proxy; see the caveat in the header)"
(cd "$(dirname "$UICA")" && python3 "$UICA" "$ROOT/$stem.o" -arch "$ARCH") \
    | tee "$stem.txt"
