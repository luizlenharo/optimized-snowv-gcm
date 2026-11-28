# Medições e análise — SNOW-V-GCM v0..v3

Etapa "Medições e análise" da proposta (24/11 – 30/11). Dados brutos, tabelas
completas e figuras em `results/campaign-20261121-160231/` (`report/report.md`,
`report/*.pdf`). Para reproduzir:

```
scripts/run_campaign.sh -R 5       # build, testes, bench ×5, builds alternativos, breakdown, perf
.venv/bin/python analysis/report.py results/campaign-...   # refaz tabelas e figuras
```

A campanha usada aqui rodou com `-R 3`, mais 2 rodadas manuais do
`build/bench` (`bench-gcc-O2-r4/r5.csv`) e as linhas de base do perf
(`perfbase-*.txt`, seção 5), medidas depois; o `run_campaign.sh` já foi
atualizado para gerá-las.

## 1. Ambiente e metodologia

- **Máquina:** Intel Core Ultra 5 125H, P-core (Redwood Cove), CPU lógica 3; a
  irmã SMT (CPU 4) ficou ociosa. Linux 7.2.15, gcc 16.2.1, clang 23.1.3,
  OpenSSL 3.6.5.
- **Frequência:** CPU 3 travada com `scaling_min_freq = scaling_max_freq =
  2,5 GHz`. O governor ficou em `powersave` e o turbo ligado, mas com min = max
  a frequência efetiva medida (ciclos ÷ ns) foi 2,49 GHz em mediana (p5 2,49,
  p95 2,53). Os Gbps abaixo valem para 2,49 GHz.
- **Métrica principal:** ciclos de núcleo pela PMU (`perf_event` + `rdpmc`),
  em ciclos por byte (cpb). Não dependem da frequência.
- **Bench:** `build/bench`, com 1001 amostras por ponto e 200 ms de
  aquecimento; IV novo a cada chamada e chave fixa; AAD = 0. O valor de cada
  rodada é a mediana das amostras. O valor reportado é a **mediana de 5
  rodadas** (processos separados).
- **Dispersão:** a mediana entre rodadas de (máx − mín) ÷ mediana é 0,48%.
  Os poucos pontos com mais de 3% têm 1 ou 2 rodadas em 5 com interferência
  passageira, visível como p90 alto na própria rodada. Exemplo: v3 seal 256 B
  deu 604, 607, 604, 743 e 926 ciclos; isolado em 10 processos, deu sempre
  604 ± 1. A mediana de 5 absorve esses casos.
- **Build:** o padrão é gcc `-O2`. Também medimos gcc `-O3` e clang `-O2`
  (seção 6).

### Correções feitas nesta etapa

1. **Ordem de avaliação em `snowv_setup` (`versions/common/snowv_avx2.h`).**
   A linha `s->hi = xor(s->hi, zext(snowv_keystream(s)))` lia `s->hi`, que a
   própria chamada modifica. Em C a ordem de avaliação desses operandos não é
   especificada. O gcc chamava a função primeiro e acertava; o clang lia o
   valor antigo, e v1–v3 reprovavam o KAT (até em `-O0`). Corrigido com uma
   variável temporária. O código gerado pelo gcc ficou idêntico (conferido
   pelo disassembly). Os builds alternativos agora rodam KAT e difftest antes
   de medir.
2. **Viés no `iv_bump` do bench.** A função gravava 8 bytes do IV e a
   implementação lia os 16 logo depois. O store forwarding falhava, e cada
   `seal` pagava ≈30 ciclos a mais. Agora a atualização é uma escrita de 16
   bytes. Medições de `seal` anteriores a esta correção estão infladas;
   `open` não foi afetado.
3. **Marcadores `MCA_BEGIN/END`** nos laços quentes da v1, da v3 e dos headers
   comuns. Sem `-DMCA_MARKERS` eles não geram código: os objetos dos builds
   normais são idênticos byte a byte.

Ferramentas novas: `bench/breakdown.c` (custo fixo por pacote; inclui os `.c`
das versões, então mede o mesmo código), `scripts/run_campaign.sh` e
`analysis/report.py`.

## 2. Resultado central: cpb do seal vs tamanho

Figuras: `report/cpb-seal.pdf` (todas, eixo log) e `report/cpb-seal-fast.pdf`
(sem v0, eixo linear).

| impl | 64 | 128 | 256 | 512 | 1024 | 1500 | 2048 | 4096 | 8192 | 16384 |
|---|---|---|---|---|---|---|---|---|---|---|
| v0 | 264.73 | 204.09 | 174.26 | 159.20 | 151.25 | 149.16 | 147.51 | 145.57 | 144.62 | 144.23 |
| v1 | 5.77 | 3.98 | 3.08 | 2.73 | 2.58 | 2.52 | 2.45 | 2.40 | 2.37 | 2.36 |
| v2 | 6.09 | 4.30 | 2.65 | 1.81 | 1.40 | 1.29 | 1.20 | 1.09 | 1.02 | 0.99 |
| v3 | **5.82** | 3.92 | 2.37 | 1.57 | 1.18 | 1.09 | 0.98 | 0.87 | 0.82 | 0.79 |
| AES-256-GCM | 6.19 | **3.43** | **1.96** | **1.37** | **0.99** | **0.91** | **0.81** | **0.71** | **0.66** | **0.64** |
| ChaCha20-Poly1305 | 15.17 | 9.34 | 5.87 | 3.20 | 2.43 | 2.49 | 2.06 | 1.86 | 1.77 | 1.72 |
| SNOW-V, só keystream¹ | 3.61 | 2.11 | 1.36 | 0.98 | 0.79 | 0.75 | 0.70 | 0.66 | 0.63 | 0.62 |
| AES-256-CTR, só keystream² | 1.98 | 1.19 | 0.84 | 0.67 | 0.58 | 0.61 | 0.54 | 0.52 | 0.50 | 0.50 |

¹ Op `keystream` da v1: `snowv_fill`, que gera o keystream bruto no modo puro,
sem ler o texto claro nem fazer XOR. Não é a coluna "SNOW-V" (cifração) do
artigo; cifrar custa um pouco mais (llvm-mca: 10,5 contra 8,0 ciclos por
bloco).
² Op `keystream` do baseline OpenSSL (AES-256-CTR, chave expandida
reaproveitada).

Gbps do seal a 2,49 GHz: v3 vai de 3,42 (64 B) a 25,2 (16 KB); AES-256-GCM vai
de 3,21 a 31,1; v1, de 3,45 a 8,47.

O `open` segue o `seal` em até ±3% na v1, na v2 e na v3 (`report/report.md`).
Na v0 e no AES-GCM o `open` é mais barato em pacotes pequenos. Em 64 B:
v0 200 contra 265 cpb; AES-GCM 5,68 contra 6,19 cpb.

**Leitura:** de v1 para v3, o cpb assintótico cai de 2,36 para 0,79 (3,0×). A
v3 vence o AES-256-GCM só em 64 B (1,06× mais vazão). De 128 B para cima, o
AES-256-GCM vence: a v3 tem 0,82–0,87 da vazão dele entre 256 B e 2 KB, e
0,81 em 16 KB. A v3 supera o ChaCha20-Poly1305 em todos os tamanhos (2,2× a
16 KB, 2,6× a 64 B).

## 3. Comparação com o artigo (Tabela 3 de [1], i7-8650U)

As máquinas são diferentes, então comparamos razões de vazão, não Gbps
absolutos. "SNOW-V" aqui é o keystream bruto da nota ¹.

| bytes | SNOW-V-GCM ÷ SNOW-V, artigo | v1 ÷ SNOW-V | v3 ÷ SNOW-V | SNOW-V-GCM ÷ AES-GCM, artigo | v1 ÷ AES-GCM | v3 ÷ AES-GCM |
|---|---|---|---|---|---|---|
| 64 | 0.52 | 0.63 | 0.62 | 0.60 | 1.07 | 1.06 |
| 256 | 0.53 | 0.44 | 0.57 | 0.80 | 0.64 | 0.83 |
| 1024 | 0.58 | 0.31 | 0.68 | 0.96 | 0.38 | 0.84 |
| 2048 | 0.61 | 0.29 | 0.71 | 1.01 | 0.33 | 0.82 |
| 16384 | 0.67 | 0.26 | 0.78 | 1.13 | 0.27 | 0.81 |

- **Custo da autenticação:** a v3 mantém 78% da vazão do keystream em 16 KB;
  o SNOW-V-GCM do artigo mantinha 67%. De 256 B para cima a v3 perde menos
  que o artigo. A v1 perde muito mais (26%), porque o GHASH dela é o ingênuo,
  um produto e uma redução por bloco; o artigo usou "uma implementação externa"
  de GHASH, que não sabemos qual é.
- **Contra o AES-256-GCM, a relação se inverte em relação ao artigo.** Lá, o
  SNOW-V-GCM ganhava do AES-GCM em mensagens longas (1,13×). Aqui a v3 perde
  (0,81×). O motivo está no próprio keystream: nesta máquina o AES-256-CTR do
  OpenSSL gera keystream a 0,50 cpb e o SNOW-V a 0,62 cpb. No i7-8650U
  (Kaby Lake) do artigo, o SNOW-V puro era 1,7× mais rápido que o AES-256-GCM
  e 1,66× mais rápido que o AES-256-CTR; aqui tem 0,80 da vazão do AES-256-CTR.
  Para empatar com o AES-GCM em regime permanente, o GHASH do SNOW-V-GCM teria
  de custar no máximo ≈0,02 cpb (seal do AES-GCM menos keystream do SNOW-V a
  16 KB, sem arredondar). Isso é cerca de 7× menos que o incremento do próprio
  OpenSSL sobre o AES-CTR (0,15 cpb) e 8× menos que o da v3 (0,17 cpb): na
  prática, inalcançável. A comparação ainda favorece o SNOW-V,
  porque o keystream do AES-CTR medido (`src/baselines/ossl.c`) é `memset` +
  cifração in-place (lê, faz XOR e grava), enquanto o `snowv_fill` só gera e
  grava. Não verificamos qual caminho de código o OpenSSL escolhe nesta CPU
  (a libcrypto é distribuída sem símbolos).

## 4. Custo fixo por pacote (objetivo 5)

Figura: `report/fixed-cost.pdf`. São medidos dois modos:

- **tp:** chamadas independentes, como pacotes seguidos num servidor;
- **lat:** cada chamada depende da saída da anterior.

Todos os valores estão em ciclos, build gcc -O2, mediana de 2001 amostras
(p10–p90 dentro de ±2%).

| peça | tp | lat |
|---|---|---|
| seal de 0 B — v1 | 233 | 254 |
| seal de 0 B — v2 | 237 | 264 |
| seal de 0 B — v3 | 224 | 246 |
| seal de 0 B — AES-256-GCM (chave fixa) | 261 | 262 |
| seal de 0 B — ChaCha20-Poly1305 | 581 | 582 |
| `snowv_setup` (16 rodadas) + z(0) + z(1) | 197 | 217 |
| H¹..H⁸ em série (v2) | 181 | 217 |
| H¹..H⁸ em árvore (v3) | 172 | 204 |
| H¹..H⁴ em série / em árvore | 68 / 75 | 106 / 105 |
| um `gfmul` (Karatsuba + redução) | 18 | 41 |
| AES-256-GCM: `EVP_EncryptInit` com chave + IV | 317 | — |
| AES-256-GCM: `EVP_EncryptInit` só com IV | 38 | — |

Ajuste `ciclos(n) = a + b·n` do seal, n ≥ 128 B, mínimos quadrados com
erro relativo:

| impl | a (custo fixo, ciclos) | b (cpb assintótico) |
|---|---|---|
| v1 | 202 | 2.354 |
| v2 | 428 | 0.980 |
| v3 | 406 | 0.779 |
| AES-256-GCM | 359 | 0.631 |
| ChaCha20-Poly1305 | 967 | 1.631 |

**Leitura:**

- **As peças batem com o ajuste.** Na v3, inicialização (197) + 8 potências
  (172) + tag e bloco de comprimento (≈30) dá ≈400 ciclos, contra a = 406. A v1
  não calcula potências, por isso a ≈ 200.
- **As 8 potências só pesam inteiras a partir de 128 B.** As potências são
  calculadas sob demanda (`ghash_npowers`): um pacote de k ≤ 8 blocos usa k
  potências. Em 64 B (4 blocos), v2 e v3 pagam inicialização (197) + 4
  potências (≈70) + tag, ≈340 ciclos de custo fixo. É menos que o AES-GCM paga
  em 64 B (≈400 ciclos), por isso a v3 vence nesse tamanho.
- **A diferença estrutural apontada na proposta aparece nos números.** Por
  pacote, o SNOW-V-GCM paga inicialização + potências, ≈370 ciclos, porque H
  depende da chave e do IV. O AES-GCM com chave fixa paga ≈38 ciclos de troca
  de IV. Se o AES-GCM tivesse de refazer chave e tabela de H a cada pacote,
  pagaria 317.
- **O intercepto do AES-GCM (a = 359) não é custo de API.** O seal de 0 B do
  AES-GCM custa 261 ciclos, e o resíduo do ajuste em 64 B é só −3 ciclos.
  Logo, o OpenSSL paga ≈100 ciclos a mais assim que há dados (início do
  caminho de cifração em bloco), e o intercepto absorve esse degrau. A
  comparação limpa de custo fixo é o seal de 0 B: v3 224 contra AES-GCM 261.
  Mas é o intercepto que vale para pacotes reais (≥ 64 B). Nos dois casos, o
  ajuste linear superestima um pouco a inclinação: os resíduos em 16 KB são
  ≈ −175 ciclos (≈1%).
- **Onde a v3 perde em 256 B:** 607 ciclos contra 502 do AES-GCM.
  Aproximadamente, ≈47 ciclos vêm do custo fixo (406 − 359) e ≈38 da
  inclinação ((0,779 − 0,631) × 256); o resto é erro do ajuste.
- **Potências em árvore contra em série:** a árvore ganha só 5% em vazão
  (172 contra 181) e 6% em latência (204 contra 217) no gcc. A execução fora
  de ordem já sobrepõe os produtos em série com o resto do código. Com 4
  potências, a árvore chega a ser mais lenta em vazão (75 contra 68), porque
  executa mais instruções (271 contra 183). No clang a diferença é maior (170
  contra 217 em vazão), porque a versão em série sai pior lá. É um resultado
  negativo útil: a profundidade da cadeia não é o gargalo.

## 5. Regime permanente: por que 0,79 cpb

### Custo incremental do GHASH sobre o keystream bruto (0,62 cpb)

| versão | cpb a 16 KB | GHASH + passada | modelo (llvm-mca, Golden Cove, gcc -O3) |
|---|---|---|---|
| v1 | 2.36 | +1.74 | `v1_ghash`: 21,1 ciclos por bloco (1,32 cpb), 74% de dependência de dados |
| v2 | 0.99 | +0.37 | `ghash_agg8`: 36,3 ciclos por 128 B (0,28 cpb), limitado por portas |
| v3 | 0.79 | +0.17 | `v3_enc`: 88,1 ciclos por 128 B (0,69 cpb) com o keystream junto |
| keystream | 0.62 | — | `snowv_fill`: 8,0 ciclos por bloco (0,50 cpb), portas 0/1/5 a ≈96% |

- **v1 → v2:** o GHASH da v1 é limitado por latência. Cada bloco espera o
  produto e a redução do anterior (≈21 ciclos por bloco, contra 41 do `gfmul`
  isolado em latência, que inclui a chamada). Agregar 8 blocos por redução
  quebra a cadeia, e o GHASH passa a ser limitado por portas: o incremento cai
  de 1,74 para 0,37 cpb.
- **v2 → v3:** a passada única tira a segunda leitura dos dados. O VPCLMULQDQ
  de 256 bits faz dois produtos por instrução. O incremento cai para 0,17 cpb.
- **O teto é o próprio SNOW-V.** llvm-mca e uiCA (Tiger Lake) concordam: o
  laço do keystream é limitado pelas portas vetoriais 0, 1 e 5, não pela cadeia
  da FSM. O uiCA dá 7,7 ciclos por bloco limitado por portas e só 3,0 pela
  cadeia de dependências. Cada bloco tem ≈23 uops vetoriais (2 AESENC, shifts,
  `vpalignr`, `vpblendd`, `vpermq`, XORs) para 3 portas. No laço da v3, o
  GHASH disputa essas mesmas portas (`vpclmulqdq` na porta 5 no modelo), então
  o stitching não "esconde" o GHASH: ele só aproveita as folgas. Por isso a v3
  fica em 0,79 e não em 0,62.
- **O modelo subestima 15–24% em relação ao medido:** 0,50 contra 0,62
  (keystream) e 0,69 contra 0,79 (v3). É coerente com a falta de um modelo do
  Redwood Cove.

### Contadores de hardware (perf stat, seal)

Uops por ciclo. As contagens são as do processo do bench (3001 amostras)
menos uma linha de base: o mesmo processo com 11 amostras e sem
aquecimento. A linha de base remove calibração e autoverificação do contador,
que respondiam por ≈20% dos ciclos. Conferência: o IPC corrigido bate com o
IPC do bench (v1 2,06 = 2,06; v3 3,63 = 3,63; AES-GCM 4,08 contra 4,12).

| impl, 16 KB | IPC | p0 | p1 | port_5_11 |
|---|---|---|---|---|
| v1 | 2.06 | 0.53 | 0.55 | 0.57 |
| v2 | 3.77 | 0.72 | 0.78 | 0.99 |
| v3 | 3.63 | 0.86 | 0.88 | 0.99 |
| AES-256-GCM | 4.08 | 0.92 | 0.93 | 1.02 |
| ChaCha20-Poly1305 | 2.81 | 0.78 | 0.80 | 0.78 |

`port_5_11` é o evento `uops_dispatched.port_5_11`, que soma as portas 5 e 11.
A descrição do perf não diz o que a porta 11 executa no Redwood Cove, então
essa coluna não é só "porta 5".

- **v1:** as portas 0 e 1 ficam ociosas quase metade do tempo, o sinal da
  cadeia de latência do GHASH.
- **v3:** as portas 0 e 1 ficam a 86–88%, com ≈1 uop por ciclo em 5+11, muito
  perto do AES-GCM (92–93% e 1,02). As duas implementações estão no limite das
  portas vetoriais, coerente com o llvm-mca e o uiCA.
- **Precisão:** os eventos são multiplexados (o perf escala as contagens), então
  a precisão é de alguns por cento.

## 6. Sensibilidade ao compilador

Figura: `report/compilers.pdf`.

| v3, seal (cpb) | 256 | 1024 | 16384 |
|---|---|---|---|
| gcc -O2 | 2.37 | 1.18 | 0.79 |
| gcc -O3 | 2.32 | 1.14 | 0.79 |
| clang -O2 | 2.31 | 1.17 | 0.81 |

Os três builds empatam dentro de ≈3% (os alternativos foram medidos numa
rodada só). No gcc -O2, o laço interno `j < 4` da v3 e o laço de
`ghash_blocks` da v2 não são desenrolados, e há acumuladores derramados na
pilha. A execução fora de ordem esconde esse custo; o gargalo continua sendo
as portas. Por esse motivo a análise estática usou o assembly do gcc -O3, o
único em que as regiões são lineares: no -O2 elas contêm desvios, e o
resultado do llvm-mca não vale.

## 7. Resultado frente ao esperado na proposta

- **"Aproximar a vazão do SNOW-V-GCM à do SNOW-V sem autenticação em mensagens
  longas":** em parte. A v3 chega a 78% do keystream bruto (artigo: 67%), e o
  GHASH custa 0,17 cpb a mais.
- **"Reduzir ou eliminar a desvantagem frente ao AES-256-GCM em 256 B a
  2 KB":** reduzida, não eliminada. Na v1, a razão de vazão v1 ÷ AES-GCM era
  0,33–0,64 nessa faixa; na v3, é 0,82–0,87. O que falta vem de duas fontes,
  em proporções parecidas a 256 B:
  - o custo fixo por pacote (inicialização + potências de H, inerente ao
    modo);
  - o keystream do SNOW-V, que nesta microarquitetura é mais lento que o
    AES-CTR.

  A v3 só vence em 64 B.

## 8. Ressalvas

- O governor ficou em `powersave` com min = max; a frequência ficou estável
  (2,49 GHz), mas não é a configuração "performance + no_turbo" do
  `bench_env.sh`. cpb não depende disso.
- Nem o llvm-mca nem o uiCA modelam o Redwood Cove. Usamos alderlake (Golden
  Cove) e TGL (Willow Cove). O uiCA aponta "Predecoder" como gargalo; isso é
  artefato da região extraída como bloco solto, sem cache de uops. Usamos só
  as estimativas por portas e por dependências.
- Só AAD = 0 foi medido; o caminho de AAD da v3 (`ghash_update256`) não tem
  números.
- Os builds gcc -O3 e clang têm uma rodada cada; diferenças abaixo de ≈3%
  entre builds não são significativas.
- O caminho de código usado pelo OpenSSL (VAES ou AES-NI, VPCLMULQDQ ou
  PCLMULQDQ) não foi identificado.

## 9. Possíveis continuações (não implementadas)

- **Sobrepor a inicialização às potências:** as 16 rodadas do `snowv_setup` e
  as potências de H são cadeias independentes depois de z(0). Hoje rodam em
  sequência dentro do custo fixo de ≈400 ciclos.
- **Potências sob demanda por grupo:** usar H¹..H⁴ com grupos de 4 blocos para
  pacotes de 128–512 B (68 contra 181 ciclos de potências).
- **Reduzir uops vetoriais do keystream nas portas 0/1/5:** por exemplo, mover
  parte do LFSR para instruções de outras portas, ou processar dois pacotes
  intercalados para preencher folgas. Isso ataca o teto de 0,62 cpb, que
  limita tudo o resto.
