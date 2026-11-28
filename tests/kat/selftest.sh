#!/bin/sh
# Selftest do KAT: prova que build/kat detecta erros.
#
#   sh tests/kat/selftest.sh [BUILD]
#
# Usa build/kat_baseline.txt (gerado por build/kat_gen com OpenSSL EVP direto)
# e exige:
#   - ossl-aes256gcm passa no arquivo de referência (e num registro isolado);
#   - o Apêndice C carrega (3 keystream + 6 aead, todos com h/mask), confere
#     byte a byte com docs/ref/snowv.txt e reprova contra um baseline;
#   - arquivo vazio e só de comentários reprovam;
#   - h/mask inconsistentes com a tag reprovam na carga;
#   - cada erro de sintaxe/validação reprova com mensagem arquivo:linha;
#   - vetor com valor esperado errado reprova; cifra errada (ChaCha) reprova;
#   - cada mutante de mutant_kinds[] sobre ossl-aes256gcm reprova.
# "Reprovar" = saída exatamente 1 (crash não conta como detecção).

B=${1:-build}
KAT=$B/kat
BASE=$B/kat_baseline.txt
REF=ossl-aes256gcm
W=$B/kat_selftest

[ -x "$KAT" ] || { echo "kat-selftest: $KAT não existe"; exit 1; }
[ -s "$BASE" ] || { echo "kat-selftest: $BASE não existe"; exit 1; }
rm -rf "$W" && mkdir -p "$W" || exit 1

n=0
fails=0

# check NOME SAÍDA_ESPERADA PADRÃO_NA_SAÍDA cmd...   (padrão vazio = não confere)
check() {
    name=$1 want=$2 pat=$3
    shift 3
    n=$((n + 1))
    log=$W/$n.log
    "$@" >"$log" 2>&1
    rc=$?
    why=""
    [ "$rc" -eq "$want" ] || why="saída $rc, esperado $want"
    if [ -z "$why" ] && [ -n "$pat" ] && ! grep -Eq -- "$pat" "$log"; then
        why="saída sem /$pat/"
    fi
    if [ -z "$why" ]; then
        echo "PASS  $name"
    else
        echo "FAIL  $name ($why; log: $log)"
        fails=$((fails + 1))
    fi
}

# Registro isolado do arquivo de referência (modo parágrafo do awk).
extract() {
    awk -v RS= -v key="$1" 'index($0, key) { print; exit }' "$BASE"
}

# mk_bad NOME ARQ_ORIGEM SCRIPT_SED  -> cria $W/NOME.txt
mk_bad() {
    sed -E "$3" "$2" >"$W/$1.txt"
}

# ---- referência ----
check "referência: $REF passa em $BASE" 0 '^OK +'"$REF"': [1-9][0-9]* ok, 0 falha' \
    "$KAT" --impl "$REF" --file "$BASE"
check "referência: cifra errada (ossl-chacha20poly1305) reprova" 1 '^FAIL ' \
    "$KAT" --impl ossl-chacha20poly1305 --file "$BASE"

A=$W/aead.txt
K=$W/ks.txt
extract "name = aes256gcm aad=20 pt=17" >"$A"
extract "name = aes256ctr ks=100" >"$K"
check "controle: registro aead isolado passa" 0 ': 1 ok, 0 falha' "$KAT" --impl "$REF" --file "$A"
check "controle: registro keystream isolado passa" 0 ': 1 ok, 0 falha' "$KAT" --impl "$REF" --file "$K"

# ---- KAT vazio nunca passa ----
: >"$W/vazio.txt"
printf '# só comentários\n\n   # indentado\n\n' >"$W/comentarios.txt"
check "arquivo vazio reprova" 1 'nenhum vetor carregado' "$KAT" --impl "$REF" --file "$W/vazio.txt"
check "arquivo só de comentários reprova" 1 'nenhum vetor carregado' \
    "$KAT" --impl "$REF" --file "$W/comentarios.txt"

# ---- Apêndice C real ----
APPC=tests/vectors/snowv_appendix_c.txt
check "Apêndice C: carrega 3 keystream + 6 aead (todos com h/mask)" 0 \
    '^aead=6 keystream=3 hmask=6$' "$KAT" --count --file "$APPC"
if [ -f docs/ref/snowv.txt ]; then
    check "Apêndice C: confere byte a byte com docs/ref/snowv.txt" 0 ': OK$' \
        python3 -I tests/kat/check_appendix_c.py "$KAT" docs/ref/snowv.txt "$APPC"
else
    echo "SKIP  Apêndice C: docs/ref/snowv.txt ausente, conferência byte a byte não feita"
fi
check "Apêndice C contra $REF reprova (ivlen 16 != 12)" 1 'usa ivlen = 12' \
    "$KAT" --impl "$REF" --file "$APPC"
# um bit trocado na tag do vetor GCM 6 deve ser pego pela checagem GHASH
awk '/^name = SNOW-V-GCM vetor 6/ { g = 1 } g && /^tag/ { sub(/9b$/, "9a"); g = 0 } { print }' \
    "$APPC" >"$W/appc-tag.txt"
check "Apêndice C com tag adulterada reprova na carga (GHASH)" 1 \
    "appc-tag.txt:[0-9]+: erro: GHASH" "$KAT" --count --file "$W/appc-tag.txt"
check "arquivo inexistente reprova" 1 '' "$KAT" --impl "$REF" --file "$W/nao-existe.txt"

# ---- erros de sintaxe/validação: saída 1 com arquivo:linha ----
syntax() {   # syntax NOME ORIGEM SCRIPT_SED
    mk_bad "$1" "$2" "$3"
    check "sintaxe: $1" 1 "$W/$1.txt:[0-9]+: erro" "$KAT" --impl "$REF" --file "$W/$1.txt"
}
syntax campo-desconhecido "$A" '/^type/a nonce = 00'
syntax hex-invalido       "$A" 's/^(tag += )./\1g/'
syntax hex-impar          "$A" 's/^(tag +=.*)$/\1a/'
syntax tag-15-bytes       "$A" 's/^(tag +=.*)..$/\1/'
syntax key-31-bytes       "$A" 's/^(key +=.*)..$/\1/'
syntax ct-menor-que-pt    "$A" 's/^(ct +=.*)..$/\1/'
syntax type-invalido      "$A" 's/^type = aead/type = aes/'
syntax campo-repetido     "$A" '/^tag/p'
syntax sem-tag            "$A" '/^tag/d'
syntax sem-type           "$A" '/^type/d'
syntax linha-sem-igual    "$A" '/^type/a lixo'
syntax campo-de-outro-tipo "$A" '/^type/a ks = 00'
# continuação sem campo anterior e linha em branco partindo o registro
{ printf '    00\n'; cat "$A"; } >"$W/orfa.txt"
syntax continuacao-orfa "$W/orfa.txt" ''
awk '{ print } /^iv/ { print "" }' "$A" >"$W/partido.txt"
syntax linha-em-branco-no-meio "$W/partido.txt" ''
syntax ks-iv-12-bytes     "$K" 's/^(iv +=.*)........$/\1/'
syntax ks-com-tag         "$K" '/^type/a tag = 00'
syntax h-sem-mask         "$A" '/^mask/d'
syntax mask-15-bytes      "$A" 's/^(mask +=.*)..$/\1/'
syntax mask-errada        "$A" 's/^(mask += )0/\1f/; t; s/^(mask += )[0-9a-f]/\10/'
syntax h-errado           "$A" 's/^(h +=  *)0/\1f/; t; s/^(h +=  *)[0-9a-f]/\10/'
# iv aead de 11 bytes: válido na carga, mas != ivlen (12) do baseline
mk_bad iv-11-bytes "$A" 's/^(iv +=.*)..$/\1/'
check "ivlen: iv de 11 bytes contra ivlen 12 reprova" 1 "iv do vetor tem 11 bytes" \
    "$KAT" --impl "$REF" --file "$W/iv-11-bytes.txt"

# ---- valor esperado errado (sintaxe ok) ----
# sem h/mask, para a tag errada passar da carga e ser pega na execução
mk_bad tag-errada "$A" '/^(h|mask) /d; s/^(tag += )0/\1f/; t; s/^(tag += )[0-9a-f]/\10/'
check "vetor com tag errada reprova" 1 'FAIL .*encrypt tag' "$KAT" --impl "$REF" --file "$W/tag-errada.txt"

# ---- implementação desconhecida ----
check "implementação desconhecida reprova" 1 'desconhecida' "$KAT" --impl nao-existe --file "$BASE"

# ---- mutantes ----
kinds=$("$KAT" --list-mutants)
if [ -z "$kinds" ]; then
    echo "FAIL  mutantes: lista vazia (kat --list-mutants)"
    fails=$((fails + 1))
fi
for k in $kinds; do
    check "mutante mut-$k:$REF reprova" 1 '^FAIL ' "$KAT" --impl "mut-$k:$REF" --file "$BASE"
done

echo "kat-selftest: $n verificações, $fails falha(s)"
[ "$fails" -eq 0 ]
