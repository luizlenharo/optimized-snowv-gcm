#!/bin/sh

B=${1:-build}
KAT=$B/kat
BASE=$B/kat_baseline.txt
REF=ossl-aes256gcm
W=$B/kat_selftest
SNOWV_TXT=${SNOWV_TXT:-docs/ref/snowv.txt}

[ -x "$KAT" ] || { echo "kat-selftest: $KAT does not exist"; exit 1; }
[ -s "$BASE" ] || { echo "kat-selftest: $BASE does not exist"; exit 1; }
rm -rf "$W" && mkdir -p "$W" || exit 1

n=0
fails=0

check() {
    name=$1 want=$2 pat=$3
    shift 3
    n=$((n + 1))
    log=$W/$n.log
    "$@" >"$log" 2>&1
    rc=$?
    why=""
    [ "$rc" -eq "$want" ] || why="exit $rc, expected $want"
    if [ -z "$why" ] && [ -n "$pat" ] && ! grep -Eq -- "$pat" "$log"; then
        why="output lacks /$pat/"
    fi
    if [ -z "$why" ]; then
        echo "PASS  $name"
    else
        echo "FAIL  $name ($why; log: $log)"
        fails=$((fails + 1))
    fi
}

extract() {
    awk -v RS= -v key="$1" 'index($0, key) { print; exit }' "$BASE"
}

mk_bad() {
    sed -E "$3" "$2" >"$W/$1.txt"
}

check "reference: $REF passes on $BASE" 0 '^OK +'"$REF"': [1-9][0-9]* ok, 0 failure' \
    "$KAT" --impl "$REF" --file "$BASE"
check "reference: wrong cipher (ossl-chacha20poly1305) fails" 1 '^FAIL ' \
    "$KAT" --impl ossl-chacha20poly1305 --file "$BASE"

A=$W/aead.txt
K=$W/ks.txt
extract "name = aes256gcm aad=20 pt=17" >"$A"
extract "name = aes256ctr ks=100" >"$K"
check "control: single aead record passes" 0 ': 1 ok, 0 failure' "$KAT" --impl "$REF" --file "$A"
check "control: single keystream record passes" 0 ': 1 ok, 0 failure' "$KAT" --impl "$REF" --file "$K"

: >"$W/empty.txt"
printf '# comments only\n\n   # indented\n\n' >"$W/comments.txt"
check "empty file fails" 1 'no vectors loaded' "$KAT" --impl "$REF" --file "$W/empty.txt"
check "comments-only file fails" 1 'no vectors loaded' \
    "$KAT" --impl "$REF" --file "$W/comments.txt"

APPC=tests/vectors/snowv_appendix_c.txt
check "Appendix C: loads 3 keystream + 6 aead (all with h/mask)" 0 \
    '^aead=6 keystream=3 hmask=6$' "$KAT" --count --file "$APPC"
if [ -f "$SNOWV_TXT" ]; then
    check "Appendix C: matches $SNOWV_TXT byte by byte" 0 ': OK$' \
        python3 -I tests/kat/check_appendix_c.py "$KAT" "$SNOWV_TXT" "$APPC"
else
    echo "SKIP  Appendix C: $SNOWV_TXT missing, byte-by-byte check not done" \
         "(set SNOWV_TXT to the pdftotext -layout output of ePrint 2018/1143)"
fi
check "Appendix C against $REF fails (ivlen 16 != 12)" 1 'uses ivlen = 12' \
    "$KAT" --impl "$REF" --file "$APPC"
awk '/^name = SNOW-V-GCM vector 6/ { g = 1 } g && /^tag/ { sub(/9b$/, "9a"); g = 0 } { print }' \
    "$APPC" >"$W/appc-tag.txt"
check "Appendix C with tampered tag fails at load (GHASH)" 1 \
    "appc-tag.txt:[0-9]+: error: GHASH" "$KAT" --count --file "$W/appc-tag.txt"
check "missing file fails" 1 '' "$KAT" --impl "$REF" --file "$W/does-not-exist.txt"

syntax() {
    mk_bad "$1" "$2" "$3"
    check "syntax: $1" 1 "$W/$1.txt:[0-9]+: error" "$KAT" --impl "$REF" --file "$W/$1.txt"
}
syntax unknown-field      "$A" '/^type/a nonce = 00'
syntax invalid-hex        "$A" 's/^(tag += )./\1g/'
syntax odd-hex            "$A" 's/^(tag +=.*)$/\1a/'
syntax tag-15-bytes       "$A" 's/^(tag +=.*)..$/\1/'
syntax key-31-bytes       "$A" 's/^(key +=.*)..$/\1/'
syntax ct-shorter-than-pt "$A" 's/^(ct +=.*)..$/\1/'
syntax invalid-type       "$A" 's/^type = aead/type = aes/'
syntax repeated-field     "$A" '/^tag/p'
syntax no-tag             "$A" '/^tag/d'
syntax no-type            "$A" '/^type/d'
syntax line-without-equals "$A" '/^type/a garbage'
syntax field-of-other-type "$A" '/^type/a ks = 00'
{ printf '    00\n'; cat "$A"; } >"$W/orphan.txt"
syntax orphan-continuation "$W/orphan.txt" ''
awk '{ print } /^iv/ { print "" }' "$A" >"$W/split.txt"
syntax blank-line-in-middle "$W/split.txt" ''
syntax ks-iv-12-bytes     "$K" 's/^(iv +=.*)........$/\1/'
syntax ks-with-tag        "$K" '/^type/a tag = 00'
syntax h-without-mask     "$A" '/^mask/d'
syntax mask-15-bytes      "$A" 's/^(mask +=.*)..$/\1/'
syntax wrong-mask         "$A" 's/^(mask += )0/\1f/; t; s/^(mask += )[0-9a-f]/\10/'
syntax wrong-h            "$A" 's/^(h +=  *)0/\1f/; t; s/^(h +=  *)[0-9a-f]/\10/'
mk_bad iv-11-bytes "$A" 's/^(iv +=.*)..$/\1/'
check "ivlen: 11-byte iv against ivlen 12 fails" 1 "vector iv has 11 bytes" \
    "$KAT" --impl "$REF" --file "$W/iv-11-bytes.txt"

mk_bad wrong-tag "$A" '/^(h|mask) /d; s/^(tag += )0/\1f/; t; s/^(tag += )[0-9a-f]/\10/'
check "vector with wrong tag fails" 1 'FAIL .*encrypt tag' "$KAT" --impl "$REF" --file "$W/wrong-tag.txt"

check "unknown implementation fails" 1 'unknown' "$KAT" --impl does-not-exist --file "$BASE"

kinds=$("$KAT" --list-mutants)
if [ -z "$kinds" ]; then
    echo "FAIL  mutants: empty list (kat --list-mutants)"
    fails=$((fails + 1))
fi
for k in $kinds; do
    check "mutant mut-$k:$REF fails" 1 '^FAIL ' "$KAT" --impl "mut-$k:$REF" --file "$BASE"
done

echo "kat-selftest: $n checks, $fails failure(s)"
[ "$fails" -eq 0 ]
