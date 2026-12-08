#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'EOF'
mca.sh — compiles a .c file to assembly and runs llvm-mca on the regions
marked with MCA_BEGIN/MCA_END (analysis/mca_markers.h).

Usage: analysis/mca.sh [-c gcc|clang] [-m CPU] [-r REGION] [-x MNEM,...] [-- CFLAGS...] FILE.c
  -c  compiler (default: clang)
  -m  llvm-mca -mcpu (default: alderlake)
  -r  analyze only region REGION (1st occurrence); default: all
  -x  fail if any of these mnemonics (optional AT&T suffix b/w/l/q) is
      missing from the analyzed region(s): checks that the compiler did
      not move the loop out of the markers
  --  ISA CFLAGS; they REPLACE the default
      "-maes -mpclmul -mavx2 -mvaes -mvpclmulqdq" (portable v0: "-- FILE.c"
      = no ISA flags; v1: "-- -maes -mpclmul -mavx2 FILE.c")
Always uses: -O2 -DMCA_MARKERS -Iinclude -Isupport -Ianalysis -S.

Output: build/analysis/<file>-<compiler>-<cpu>[-<region>].{s,txt}
  .s   = exactly what llvm-mca read (without .loc/.file)
  .txt = header with the caveat + full report (timeline,
         bottleneck analysis, resource pressure)
and prints a summary per region (Block RThroughput, IPC, uOps/iter,
most loaded ports).
EOF
    exit 64
}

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
SRC=${!#}
EXTRA=("${@:1:$#-1}")
[ "$SAW_DD" -eq 1 ] || [ ${#EXTRA[@]} -eq 0 ] || usage
ISA=(-maes -mpclmul -mavx2 -mvaes -mvpclmulqdq)
[ "$SAW_DD" -eq 1 ] && ISA=("${EXTRA[@]}")

case $CC_SEL in gcc|clang) ;; *) echo "mca.sh: -c gcc|clang" >&2; exit 64 ;; esac
command -v "$CC_SEL" >/dev/null || { echo "mca.sh: $CC_SEL not found" >&2; exit 1; }
command -v llvm-mca >/dev/null || { echo "mca.sh: llvm-mca not found" >&2; exit 1; }
[ -f "$SRC" ] || { echo "mca.sh: $SRC does not exist" >&2; exit 1; }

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

sed -i -E '/^[[:space:]]*\.loc[[:space:]]/d; /^[[:space:]]*\.file[[:space:]]+[0-9]/d' "$RAW"

if [ -n "$REGION" ]; then
    python3 "$HERE/mcatool.py" keep "$RAW" "$REGION" > "$RAW.keep" || { rm -f "$RAW.keep"; exit 1; }
    mv "$RAW.keep" "$OUT/$tag.s"
else
    cp "$RAW" "$OUT/$tag.s"
fi

mapfile -t regions < <(python3 "$HERE/mcatool.py" list "$OUT/$tag.s")
if [ ${#regions[@]} -eq 0 ]; then
    echo "mca.sh: WARNING: no LLVM-MCA marker in $SRC (built with mca_markers.h?);" \
         "analyzing the whole file, which rarely makes sense" >&2
fi

MCA_OPTS=(-mtriple=x86_64-unknown-linux-gnu -mcpu="$MCPU"
          -timeline -timeline-max-iterations=3
          -bottleneck-analysis -resource-pressure)
{
    echo "# mca.sh — $(date -Iseconds)"
    echo "# source    : ${SRC#"$ROOT"/}"
    echo "# compiler  : $("$CC_SEL" --version | head -n1)"
    echo "# CFLAGS    : ${CFL[*]}"
    echo "# llvm-mca  : $(llvm-mca --version | grep -m1 -o 'LLVM version [0-9.]*') ${MCA_OPTS[*]}"
    echo "# regions   : ${regions[*]:-<none>}"
    echo "# CAVEAT    : LLVM has no Redwood Cove model (Core Ultra 5 125H, Meteor Lake)."
    echo "#             -mcpu=$MCPU; alderlake (Golden Cove) is the closest approximation and"
    echo "#             -mcpu=meteorlake uses the same model in LLVM 23. Numbers are indicative."
    echo
    llvm-mca "${MCA_OPTS[@]}" "$OUT/$tag.s"
} > "$OUT/$tag.txt"

echo "== llvm-mca $base ($CC_SEL, -mcpu=$MCPU; Redwood Cove proxy) -> $OUT/$tag.txt"
python3 "$HERE/mcatool.py" summary "$OUT/$tag.txt"

nrep=$(grep -c '^\[[0-9]*\] Code Region' "$OUT/$tag.txt" || true)
if [ ${#regions[@]} -gt 0 ] && [ "$nrep" -ne ${#regions[@]} ]; then
    echo "mca.sh: ERROR: ${#regions[@]} regions in the .s, $nrep in the report" >&2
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
                echo "mca.sh: ERROR: '$mn' missing from region '$r' (did the compiler move the code?)" >&2
                exit 1
            fi
        done
    done
    echo "  -x check          : ok ($EXPECT)"
fi
