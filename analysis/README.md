# analysis/ — análise de microarquitetura e gráficos

Ferramentas para explicar os ganhos e limites de cada versão (v0..v3):
llvm-mca e uiCA (análise estática do laço quente), `perf stat` (contadores
de hardware) e `plot.py` (cpb e Gbps vs tamanho). Nada aqui depende da
biblioteca; `demo_kernel.c` permite testar tudo antes de existir uma versão.

```
make mca-demo           # llvm-mca no laço de demonstração (clang e gcc)
make analysis-selftest  # testa o pipeline (incluído em `make selftest`)
```

## Marcar o laço quente

```c
#include "mca_markers.h"
for (...) {              /* laço em regime permanente */
    MCA_BEGIN("v3_main");
    ...                  /* corpo: 128/256 B por iteração */
    MCA_END("v3_main");
}
```

Os marcadores só existem com `-DMCA_MARKERS` (o mca.sh passa essa flag); em
builds normais e de benchmark eles somem. Ponha-os em volta do **corpo do
laço**, não da função inteira. Eles não são barreira para instruções comuns:
confira a região no `.s` (o mca.sh lista os mnemônicos; `-x` falha se faltar
algum mnemônico esperado).

## mca.sh — llvm-mca

```
analysis/mca.sh [-c gcc|clang] [-m CPU] [-r REGIÃO] [-x MNEM,...] [-- CFLAGS...] FILE.c
analysis/mca.sh -c gcc -x vaesenc,vpclmulqdq versions/v3/snowv_gcm_v3.c
analysis/mca.sh -- -maes -mpclmul -mavx2 versions/v1/snowv_gcm_v1.c   # flags da v1
analysis/mca.sh -- versions/v0/snowv_gcm_v0.c                         # sem flags de ISA
```

O script compila com `-O2 -DMCA_MARKERS` e as flags de ISA. O padrão é
`-maes -mpclmul -mavx2 -mvaes -mvpclmulqdq`; o que vier depois de `--`
substitui esse padrão. Depois roda `llvm-mca -timeline -bottleneck-analysis
-resource-pressure`. Grava `build/analysis/<arq>-<cc>-<cpu>[-<região>].s`
(exatamente o que o llvm-mca leu) e `.txt` (relatório com cabeçalho). Na
tela, imprime por região: Block RThroughput, ciclos por iteração simulados,
IPC, uOps por iteração, as 3 portas mais pressionadas, os gargalos e os
mnemônicos. gcc e clang funcionam. A saída do gcc com `-g` traz
`.loc ... view`, que o llvm-mca rejeita, então o script remove `.loc` e
`.file N`.

## uica.sh — uiCA

```
analysis/uica.sh [-c gcc|clang] [-r REGIÃO] [-a ARCH] [-E] [-- CFLAGS...] FILE.c|FILE.s
analysis/uica.sh analysis/demo_kernel.c   # usa uiCA/uiCA.py da raiz, ou $UICA
```

O script extrai o corpo da região (mesmos marcadores) e o monta com `as`
num `.o`, gerando `build/analysis/*.uica.{s,o,dis}`. Depois roda
`uiCA.py arquivo.o -arch TGL`. Com `-E`, só extrai e monta. Sem `$UICA`,
o script mostra como instalar o uiCA e sai com 2. O caminho com o uiCA de
fato **não foi testado** (o uiCA não está instalado); a extração e a
montagem foram testadas.

## perfstat.sh — perf stat

```
analysis/perfstat.sh [-C CPU] [-r N] [-e EVENTOS] [-o ARQ] -- CMD [ARGS...]
```

Fixa o comando na CPU 3 (P-core) com `taskset`. Irmãos SMT nesta máquina:
(0,5) (1,2) (3,4) (6,7); deixe o irmão ocioso. Mede cycles, instructions,
branch-misses, `uops_issued.any` e `uops_dispatched.port_*`, como
`cpu_core/EV/` no kernel híbrido. Os eventos levam `:u` porque
`perf_event_paranoid` vale 2. Cada evento é testado antes e os
desconhecidos são descartados. Os nomes de porta são os do Golden Cove e
não foram conferidos no Redwood Cove. Sem `perf`, o script sai com 2. O
benchmark já lê ciclos e instruções sozinho (`perf_event_open`), então cpb
e IPC não dependem deste script.

## plot.py — tabela e gráfico

```
analysis/plot.py [--op seal|open|keystream] [--aadlen N] [--table|--markdown|--plot OUT.png|OUT.pdf] CSV...
analysis/plot.py --markdown results/*.csv
.venv/bin/python analysis/plot.py --plot fig/cpb.pdf results/*.csv   # gera também fig/cpb-gbps.pdf
```

O script valida o cabeçalho do CSV do benchmark de forma estrita e avisa se
os metadados indicam medida imprópria para publicação: `governor` diferente
de performance, `no_turbo` igual a 0 ou `cycles_source` igual a tsc. A
tabela usa só a stdlib. O gráfico precisa de matplotlib e mostra cpb vs
tamanho (eixo log2, de 64 a 16384) com faixa p10–p90, mais um segundo
gráfico de Gbps. `testdata/synthetic_*.csv` têm **números falsos**, só para
teste. O caminho `--plot` foi exercitado apenas com um matplotlib falso; a
renderização real ainda não foi vista.

## Ressalvas

- **Sem modelo do Redwood Cove.** Nem o llvm-mca nem o uiCA modelam o
  P-core do Core Ultra 5 125H. No llvm-mca usamos alderlake (Golden Cove);
  no uiCA, que não tem Golden Cove, usamos TGL (Willow Cove). No LLVM 23, `-mcpu=meteorlake` usa o mesmo modelo do
  alderlake (a saída é idêntica). Diferenças reais entre os núcleos não
  aparecem, então os números são indicativos. Para medir de verdade, use
  perf e o benchmark.
- **Turbo e governor.** Para medidas publicáveis, use
  `governor=performance` e `no_turbo=1`. Ciclos de núcleo dependem pouco da
  frequência; ns e Gbps dependem muito.
- **Ferramentas ausentes nesta máquina:**
  - perf: `sudo pacman -S perf`
  - uiCA: `git clone https://github.com/andreas-abel/uiCA.git ~/src/uiCA && cd ~/src/uiCA && ./setup.sh`,
    depois `export UICA=~/src/uiCA/uiCA.py`
  - matplotlib: `python -m venv .venv && .venv/bin/pip install matplotlib`
