# Roteiro de fala: SNOW-V-GCM (30 min)

- Cada título traz o número que aparece no canto do slide. Páginas divisórias não têm número.
- Texto corrido é fala. Linhas com `>` são lembretes de palco e não devem ser lidas.
- Números: campanha `results/campaign-20261121-160231`. Se `report/numeros.tex` for regerado, confira os valores daqui.

| Bloco | Slides | Alvo | Relógio no fim | Só a leitura (130 pal/min) |
|---|---|---|---|---|
| Capa, motivação e objetivos | capa, 1–2 | 3 min | 3 min | 2,5 min |
| SNOW-V, GCM e GHASH | 3–5 | 5 min | 8 min | 4,5 min |
| As quatro versões | 6–7 | 6 min | 14 min | 5 min |
| Validação e metodologia | 8–9 | 3 min | 17 min | 2,5 min |
| Resultados e análise | 10–16 | 11 min | 28 min | 9,5 min |
| Conclusão | 17–18 | 2 min | 30 min | 1,5 min |

São cerca de 3300 palavras, uns 25 min de leitura corrida. A folga até 30 min é para apontar figuras, trocar de slide e pausar. Os tempos são estimativa: ensaie com cronômetro.

Se atrasar, corte nesta ordem: 12/18 (fale só da última linha da tabela), a parte do store forwarding no 9/18, a lista de correções no 6/18.

---

## Bloco 1: motivação e objetivos (3 min)

### Capa

Bom dia. Meu nome é Luiz Felipe, e meu projeto é uma implementação do SNOW-V-GCM em que a autenticação foi otimizada de duas formas: com GHASH agregado e com passada única sobre os dados. Vou mostrar o que foi implementado, como validei, quanto ganhei e, principalmente, onde o desempenho para e por quê.

> Ajuste a saudação ao horário.

### Divisória: Motivação

> Passe direto.

### 1/18: SNOW-V: uma cifra de fluxo para o 5G em software

O SNOW-V foi proposto em 2019 por Ekdahl, Johansson, Maximov e Yang, pensando no 5G. A ideia é ter uma cifra de 256 bits que rode rápido em software, aproveitando as instruções de AES e as instruções vetoriais dos processadores comuns.

Além da cifra, o artigo define um modo autenticado, o SNOW-V-GCM. Ele usa o keystream do SNOW-V para cifrar e o GHASH, a mesma função do GCM, para gerar a tag.

> Aponte a coluna de 16 KB.

O problema está nesta tabela, com números do próprio artigo. Em 16 KB, o SNOW-V sozinho chega a 58 gigabits por segundo. Com autenticação, cai para 39. Um terço da vazão se perde na autenticação. E em pacotes de até 1 KB, quem ganha é o AES-256-GCM: em 64 bytes, por exemplo, ele faz 8,54 gigabits por segundo, contra 5,16 do SNOW-V-GCM.

Os autores dizem que uma implementação otimizada poderia dar um resultado melhor. Foi daí que saiu o projeto.

### 2/18: Objetivos (da proposta)

Cada objetivo da proposta virou uma versão do código. A v0 é a referência portável, validada pelos vetores do artigo. A v1 reproduz a implementação vetorial dos autores e serve de linha de base. A v2 troca o GHASH por um agregado, com uma redução a cada oito blocos. A v3 junta tudo em uma passada só, com multiplicações de 256 bits.

O quinto objetivo é de medição: quantificar o custo fixo de cada pacote e comparar com o AES-256-GCM e o ChaCha20-Poly1305 do OpenSSL.

A meta era ficar competitivo com o AES-GCM também entre 256 bytes e 2 KB. Já adianto: a distância diminuiu bastante, mas não zerou. Boa parte da apresentação é explicar por quê.

---

## Bloco 2: SNOW-V, GCM e GHASH (5 min)

### Divisória: SNOW-V, GCM e GHASH

Começo pelo mínimo de teoria necessário para entender os resultados.

### 3/18: SNOW-V

> Percorra a figura da esquerda para a direita.

À esquerda estão dois registradores de deslocamento com realimentação linear, o A e o B. Cada um tem 16 células de 16 bits, 256 bits cada, 512 no total. A cada passo, eles andam oito células.

À direita está a máquina de estados finitos, com três registradores de 128 bits: R1, R2 e R3. Ela consome duas palavras dos LFSRs, T1 e T2. O R2 recebe uma rodada de AES aplicada no R1, e o R3 recebe uma rodada de AES aplicada no R2. O R1 recebe uma soma, seguida de uma permutação de bytes, a sigma.

A saída é R1 somado com T1, em palavras de 32 bits, e depois XOR com R2. São 16 bytes de keystream por passo.

Para o desempenho, dois fatos importam. Primeiro, cada bloco usa só duas rodadas de AES, e cada uma é uma única instrução em hardware. Segundo, antes do primeiro bloco útil existem 16 passos de inicialização, e isso se paga em todo pacote.

### 4/18: SNOW-V-GCM: H depende do IV

> Compare as duas colunas.

Esta é a diferença estrutural mais importante do trabalho. No SNOW-V-GCM, o primeiro bloco de keystream é a chave H do GHASH. O segundo bloco é a máscara M da tag. Só do terceiro em diante o keystream cifra os dados.

Como o keystream depende da chave e do IV, H também depende do IV. Muda o pacote, muda o IV, muda o H.

No AES-GCM, H é a cifração do bloco zero, que depende só da chave. Um servidor calcula H e as potências dele uma vez e reaproveita em todos os pacotes daquela chave.

O SNOW-V-GCM não permite isso: todo pacote paga a inicialização e o cálculo das potências de H. É uma propriedade do modo, e nenhuma implementação consegue evitar. Dá para baratear o cálculo, mas não dá para guardar o resultado de um pacote para o outro. Esse custo volta na parte de resultados.

### 5/18: GHASH: de Horner para agregação

> É o slide conceitual mais importante. Vá devagar.

O GHASH trabalha no corpo de dois elevado a 128. Cada bloco entra por XOR no acumulador, e o acumulador é multiplicado por H. É o método de Horner para avaliar um polinômio no ponto H: os blocos da mensagem são os coeficientes, e o primeiro bloco acaba multiplicado pela maior potência.

A multiplicação usa a instrução PCLMULQDQ, que faz um produto sem vai-um de 64 bits. Um produto de 128 por 128 precisaria de quatro dessas instruções. Com Karatsuba, multiplico a soma das metades de um operando pela soma das metades do outro, e o termo do meio sai descontando os dois produtos que já tenho. Bastam três. E, como aqui somar é XOR, não há vai-um nem sinal para tratar. Depois vem a redução módulo P.

O problema do Horner é a dependência: cada bloco precisa esperar o resultado do bloco anterior. Medindo a função de produto com redução isolada, dá uns 41 ciclos quando cada produto espera o anterior, e um a cada 18 quando são independentes. No Horner eles não são independentes, e o processador fica com unidades ociosas.

> Aponte a fórmula.

A saída é expandir oito passos. O primeiro bloco, já somado ao acumulador, multiplica H à oitava. O segundo, H à sétima, e assim até o oitavo, que multiplica H. Agora os oito produtos são independentes.

E como a redução é linear, posso somar os oito produtos de 256 bits e reduzir uma vez só. O limite deixa de ser latência e passa a ser vazão. Essa distinção organiza toda a análise.

O preço são as potências de H, de dois a oito, que no SNOW-V-GCM são recalculadas a cada pacote.

---

## Bloco 3: as quatro versões (6 min)

### Divisória: As quatro versões

Com isso, dá para apresentar as versões.

### 6/18: As quatro versões

> Leia a tabela linha por linha.

A tabela mostra o que muda de uma versão para a outra.

A v0 é C portável, baseada no apêndice D do artigo, com GHASH bit a bit. É lenta de propósito: ela existe para ser simples e servir de oráculo de corretude.

A v1 é a linha de base. O SNOW-V usa AES-NI e AVX2, como no apêndice E. O GHASH é o direto: um produto e uma redução por bloco. A cada oito blocos, são 32 multiplicações sem vai-um e oito reduções.

A v2 tem exatamente o mesmo SNOW-V e muda só o GHASH. Com Karatsuba e agregação, são 24 multiplicações e uma redução por grupo de oito blocos.

A v3 também mantém o SNOW-V. Ela usa a versão de 256 bits da instrução, que faz dois produtos por vez, e por isso são 12 instruções por grupo. E é a única com uma passada só sobre os dados.

Manter o SNOW-V igual nas três foi intencional: assim, qualquer diferença entre v1, v2 e v3 vem da autenticação, e não da cifra.

Todas seguem o mesmo contrato: não exigem alinhamento, não exigem folga no fim do buffer, funcionam in-place e comparam a tag em tempo constante.

Para cumprir esse contrato, precisei corrigir quatro coisas no código do artigo. O decrypt vetorial escrevia no buffer do texto cifrado. A multiplicação do GHASH violava a regra de strict aliasing do C. Uma tag inválida chamava exit e derrubava o programa. E o código exigia 16 bytes de folga no fim dos buffers.

### 7/18: v2 e v3

Agora um pouco mais de detalhe sobre a v2 e a v3.

A v2 calcula as potências de H em série, cada uma a partir da anterior, e processa grupos de oito blocos com uma redução cada. Se sobram menos de oito blocos, digamos k, ela usa as potências de H elevado a k até H, também com uma redução só.

E ela só calcula as potências que o pacote vai usar. Um pacote de 64 bytes tem quatro blocos, então calcula quatro potências, e não oito. Guardem esse detalhe, porque ele explica um dos resultados.

A v3 muda três coisas.

A primeira é a VPCLMULQDQ. Cada registrador de 256 bits carrega dois blocos, e as potências ficam guardadas aos pares: H à oitava com H à sétima, H à sexta com H à quinta, e assim por diante.

A segunda é a passada única. Na v1 e na v2 são dois laços: um cifra o buffer inteiro, e o outro volta ao começo para autenticar. Na v3 existe um laço só, em grupos de 128 bytes.

> Aponte a figura: a linha do GHASH está deslocada um grupo para a direita.

Mas há um obstáculo. Na cifração, o GHASH de um grupo precisa do texto cifrado desse mesmo grupo, que ainda não está pronto. A solução é um pipeline de software, como na figura: enquanto o laço gera o keystream do grupo g, ele faz o GHASH do grupo g menos um. As duas tarefas ficam independentes dentro do laço, e eu intercalo as instruções delas no código. Isso é o stitching: o processador preenche as folgas de uma com o trabalho da outra. O primeiro grupo só cifra, e o último só autentica, como aparece nas pontas da figura.

Na decifração o atraso não é necessário, porque o texto cifrado já está todo na memória. O GHASH e o keystream do mesmo grupo andam juntos.

A terceira mudança é calcular as potências em árvore. De H sai H ao quadrado. De H ao quadrado saem a terceira e a quarta potências. Da quarta saem as outras quatro, de uma vez. Em vez de uma cadeia de sete multiplicações, a profundidade cai para três. Parece um ganho grande. Nos resultados, vocês vão ver que não foi.

---

## Bloco 4: validação e metodologia (3 min)

### Divisória: Validação e metodologia

> Passe direto.

### 8/18: Validação: antes de medir, provar que está certo

Antes de medir, eu precisava ter certeza de que as versões estavam corretas. São quatro camadas de teste.

Primeiro, os nove vetores do apêndice C do artigo, incluindo a operação in-place e a rejeição de mensagens adulteradas. Segundo, um teste diferencial com dez mil entradas aleatórias, comparando cada versão com a v0, com tamanhos de borda e canários para detectar escrita fora do buffer. Terceiro, o GHASH isolado, contra uma referência bit a bit que validei no OpenSSL. Quarto, mutantes: implementações erradas de propósito, para garantir que os testes reprovam. Um teste que nunca falha não prova nada.

> Aponte o bloco de alerta.

Isso pegou um bug real. Nesta linha, a função f altera o campo hi, que também é lido na mesma expressão. Em C, essa ordem de avaliação não é especificada. O gcc chamava a função primeiro e acertava por acaso. O clang lia o valor antigo do campo e reprovava nos vetores. Uma variável temporária resolveu. Desde então, todo build alternativo passa pelos testes antes de ser medido.

### 9/18: Metodologia de medição

As medições foram em um Core Ultra 5 125H, com o processo fixo em um núcleo de desempenho, a outra thread do núcleo ociosa e a frequência travada em 2,49 gigahertz.

A métrica é ciclos por byte, lida direto do contador de desempenho, então não depende da frequência. Cada ponto tem 1001 amostras, e reporto a mediana de cinco rodadas. A dispersão mediana entre rodadas foi de 0,48%.

Cada pacote usa um IV novo. No AES-GCM do OpenSSL, a chave fica fixa e só o IV muda, que é o uso real e também o caso mais favorável a ele.

> Aponte o bloco de alerta.

Uma lição daqui: meu benchmark gravava 8 bytes do IV, e a cifra lia 16 logo em seguida. O store forwarding falhava, e cada seal pagava uns 30 ciclos a mais. Em um pacote pequeno, isso distorce o resultado. Os números que vou mostrar já estão corrigidos.

---

## Bloco 5: resultados e análise (11 min)

### Divisória: Resultados

Vamos aos resultados.

### 10/18: Ciclos por byte do seal

> Explique os eixos antes das curvas.

Este é o gráfico central. No eixo horizontal está o tamanho da mensagem, e no vertical, ciclos por byte do seal. Menor é melhor.

Todas as curvas descem, porque o custo fixo vai sendo diluído em mais bytes. A verde-escura, lá em cima, é o ChaCha20-Poly1305, que fica acima da v3 em todos os tamanhos. A laranja com quadrados é a v1, que para de melhorar cedo, perto de 2,4 ciclos por byte. A v2 e a v3 descem bem mais, e a v3 fica logo acima do AES-256-GCM.

A tracejada é o keystream do SNOW-V sozinho, sem autenticação. Ela é o piso de qualquer versão minha. A distância vertical entre uma curva e a tracejada é o que essa versão paga para autenticar. Vejam que a v1 fica longe do piso em qualquer tamanho grande, enquanto a v3 quase encosta nele. E vejam também que a curva do AES-GCM encosta no piso à direita: é um sinal do que vem adiante.

### 11/18: Em números (cpb, menor é melhor)

Em números: em 16 KB, a v1 faz 2,36 ciclos por byte, e a v3 faz 0,79. É um ganho de 2,97 vezes. A maior parte vem já na v2, que chega a 0,99. O AES-256-GCM faz 0,64.

Na faixa da meta, em 256 bytes a v3 faz 2,37, contra 1,96 do AES-GCM. Em 2 KB, 0,98 contra 0,81. Contra o ChaCha20-Poly1305, a v3 vence sempre: em 16 KB, 0,79 contra 1,72.

A v3 só ganha do AES-GCM em 64 bytes: 5,82 contra 6,19. E, para ser justo, nesse tamanho a v1 ainda é um pouquinho melhor, com 5,77, porque não gasta nada com potências de H.

> Aponte a última linha.

Reparem no keystream sozinho: 0,62 em 16 KB. É quase o mesmo que o AES-GCM inteiro, já com autenticação. Esse número vai explicar o resultado final.

### 12/18: Comparação com o artigo (razões de vazão)

Para comparar com o artigo, uso razões de vazão, porque as máquinas são diferentes.

> Percorra os três pares de linhas.

No primeiro par, quanto da vazão do keystream sobra depois de autenticar. Em 16 KB, sobrava 0,67 no artigo, e na v3 sobra 0,78. Em 64 bytes, 0,52 no artigo e 0,62 aqui. Ou seja, relativa à cifra, a autenticação ficou mais barata em toda a tabela.

No segundo par, o SNOW-V-GCM contra o AES-GCM. No artigo, ele ganhava: 1,13. Aqui, ele perde: 0,81. A relação se inverteu.

O terceiro par mostra a causa. No artigo, o keystream do SNOW-V era 1,66 vez mais rápido que o AES em modo contador. Nesta máquina, ele tem 0,80 da vazão do AES.

Uma observação sobre justiça: o keystream do SNOW-V que eu meço só gera e grava, enquanto o do AES-CTR também lê e faz XOR. A comparação até favorece o SNOW-V, e mesmo assim ele perde.

### 13/18: Custo fixo por pacote (objetivo 5)

> Slide denso. Comece pela tabela da direita.

Este slide responde ao quinto objetivo: quanto custa um pacote antes de qualquer byte.

À direita estão as peças. A inicialização com os dois primeiros blocos custa 197 ciclos. As oito potências custam 181 em série ou 172 em árvore. A árvore ganhou só 5%: a execução fora de ordem já sobrepunha boa parte da versão em série. Na teoria, cortar a profundidade de sete para três deveria render bem mais. Foi um resultado negativo, mas útil: a profundidade da cadeia não era o gargalo.

Somando inicialização e potências em árvore, são 369 ciclos por pacote, a partir de 128 bytes, que é quando entram as oito potências. No AES-GCM com chave fixa, trocar só o IV custa 38. Se ele também trocasse a chave, pagaria 317, já perto dos nossos 369.

> Agora a tabela da esquerda, primeiras linhas, e depois as duas últimas da direita.

Aqui existe uma aparente contradição. No pacote vazio, a v3 ganha: 224 ciclos contra 261. Mas no ajuste linear, a mais b vezes n, o custo fixo da v3 é 406, e o do AES-GCM é 359.

Os dois números estão certos, mas medem coisas diferentes. O primeiro é um pacote real de zero bytes. O segundo é onde a reta, ajustada de 128 bytes para cima, cruza o eixo. O pacote vazio usa uma potência só, e em 64 bytes são quatro. Por isso a v3 ganha nesses tamanhos. De 128 bytes para cima entram as oito, e a v3 perde. Do lado do OpenSSL, há um degrau de cerca de cem ciclos assim que existem dados para cifrar, e o ajuste incorpora esse degrau.

### 14/18: Regime permanente: custo do GHASH sobre o keystream

Em 16 KB, o custo fixo quase some, e dá para isolar o GHASH: é o seal menos o keystream sozinho.

> Aponte a coluna +GHASH.

Na v1, a autenticação acrescenta 1,74 ciclo por byte. Na v2, 0,37. Na v3, 0,17. É uma queda de cerca de dez vezes da v1 para a v3, sem mudar nada na cifra.

A última coluna é o diagnóstico do llvm-mca. O GHASH da v1 é limitado por dependência, a cadeia do Horner. Da v2 em diante, o limite são as portas de execução. Então cada passo atacou um problema diferente. Da v1 para a v2, a agregação quebrou a cadeia de latência: os produtos passaram a se sobrepor. Da v2 para a v3, já sem cadeia para quebrar, o ganho veio de fazer menos trabalho: os produtos de 256 bits cortam pela metade as instruções de multiplicação, e a passada única elimina a segunda leitura dos dados.

Uma ressalva: não existe modelo do Redwood Cove nessas ferramentas. Usei os de microarquiteturas vizinhas, e eles subestimam o medido em 15 a 24%. Por isso confio no diagnóstico, porta ou dependência, e não no valor absoluto.

### 15/18: Onde está o limite: portas, não latência

Minha hipótese inicial era que o keystream fosse limitado pela cadeia da máquina de estados: R1 passa pela AESENC, vira R2, e R2 volta para R1. Parecia razoável, porque essa cadeia existe e não dá para quebrar. Mas os dados refutaram a hipótese.

Cada instrução vira uma ou mais micro-operações, e cada uma precisa de uma porta de execução. As vetoriais que uso disputam três portas: 0, 1 e 5. São 26 micro-operações por bloco, quase todas vetoriais. O uiCA estima 7,7 ciclos por bloco pelo limite das portas e só 3,0 pela dependência. Ou seja, a cadeia existe, mas sobra tempo nela. O que falta é porta.

> Aponte a tabela do perf stat.

E os contadores do processador confirmam. Na v1, as portas 0 e 1 trabalham pouco mais da metade do tempo: é a assinatura da cadeia do GHASH. Na v3, sobem para 0,86 e 0,88, perto do AES-GCM, com 0,92 e 0,93. O número de instruções por ciclo conta a mesma história: 2,06 na v1, 3,63 na v3. A última coluna é um contador único que soma as portas 5 e 11, então não é só a porta 5.

A conclusão é que a v3 está praticamente no limite das portas vetoriais. No laço fundido, o GHASH disputa essas portas com o keystream. O stitching não esconde o GHASH: ele só aproveita as folgas que sobram.

### 16/18: Por que a v3 não alcança o AES-256-GCM

> Faça a conta devagar. É a mensagem principal.

Juntando tudo, dá para responder por que a v3 não alcança o AES-GCM.

No regime permanente, o seal é keystream mais GHASH. Só o keystream do SNOW-V custa 0,62 ciclo por byte. O AES-256-GCM inteiro custa 0,64. Para empatar, meu GHASH teria de custar no máximo 0,02. O incremento do próprio OpenSSL sobre o AES-CTR é 0,15, e o da v3 é 0,17. Na autenticação, estou quase igual ao OpenSSL. O que falta não está no GHASH, está no keystream. Em tese, mesmo que eu trocasse meu GHASH pelo do OpenSSL, a diferença cairia só 0,02, e eu continuaria atrás.

Nos pacotes pequenos, o custo fixo é parecido, mas a partir de 128 bytes entram as oito potências, que o AES-GCM não recalcula.

Então a premissa do artigo, de que o SNOW-V é muito mais rápido que o AES em modo contador, não vale nesta microarquitetura.

---

## Bloco 6: conclusão (2 min)

### Divisória: Conclusão

> Passe direto.

### 17/18: Conclusão

Para concluir: implementei quatro versões, validadas por vetores, teste diferencial, GHASH isolado e mutantes.

O custo da autenticação acima do keystream caiu de 1,74 para 0,17 ciclo por byte. A v3 mantém 0,78 da vazão do keystream, contra 0,67 no artigo. Ela supera o ChaCha20-Poly1305 em todos os tamanhos medidos, e o AES-256-GCM só em 64 bytes. Então a meta de 256 bytes a 2 KB foi atingida em parte: a v3 ficou com 82 a 87% da vazão do AES-GCM nessa faixa, enquanto a v1 tinha de 33 a 64%.

Os dois limites são o custo fixo por pacote, que vem do modo, e o keystream preso às portas vetoriais, que vem da microarquitetura.

### 18/18: Trabalhos futuros

Vejo duas continuações. A primeira é sobrepor a inicialização às potências de H, já que depois do primeiro bloco são cadeias independentes. A segunda é usar grupos de quatro blocos em pacotes de 128 a 512 bytes, com só quatro potências.

### Obrigado! Perguntas?

Era isso. Obrigado, e fico à disposição para perguntas.

---

## Só se perguntarem (fora do tempo)

### Por que uma redução só para 8 produtos está certa?

Porque reduzir módulo P é uma operação linear sobre o corpo de dois elementos: reduzir a soma dá o mesmo que somar as reduções. Então posso somar os oito produtos de 256 bits e reduzir uma vez. O termo do meio do Karatsuba também é linear e por isso é combinado uma vez por grupo. A inversão de bytes e o deslocamento de um bit existem porque o GCM numera os bits ao contrário.

### O decrypt da v3 escreve o texto claro antes de verificar a tag

É verdade, porque em uma passada única a tag só fica pronta no fim. Se a verificação falha, todos os bytes de saída são zerados antes de a função retornar menos um. Depois do retorno, quem chamou nunca vê texto claro não autenticado. No in-place, cada bloco é lido e entra no GHASH antes de ser sobrescrito.

### Por que a v3 não usa VAES?

As duas AESENC de cada bloco atuam sobre R1 e R2, que mudam a cada bloco. Juntá-las em um registrador de 256 bits exige inserir e extrair metades toda vez. Como o laço é limitado por portas, a dúvida é se a micro-operação economizada compensa essas outras. Não medi, então está em aberto. Dois pacotes em paralelo, um por metade, seria outra opção, mas muda a API.

### O compilador importa?

Pouco. O gcc com -O2 não desenrola o laço interno da v3 e guarda acumuladores na pilha. Mesmo assim, os três builds ficam dentro de cerca de 3%: em 16 KB, 0,79, 0,79 e 0,81. A execução fora de ordem esconde as instruções extras, porque o gargalo são as portas. Ressalva: gcc -O3 e clang têm uma rodada só, então diferenças desse tamanho não são significativas.

### A v0 é segura contra canais laterais?

Não. Ela usa S-box em tabela e desvios que dependem de dados secretos. Serve só como oráculo de corretude. As versões de 1 a 3 usam AES em hardware e máscaras no lugar de desvios. E a v0 é necessária porque os nove vetores são pequenos: com ela, comparo qualquer entrada, como blocos parciais, AAD longo e pacotes de 16 KB.

### E o desempenho da v0?

A v0 fica em torno de 144 ciclos por byte em 16 KB, contra 0,79 da v3. Ela foi deixada fora do gráfico principal porque achataria as outras curvas.

### Outras perguntas prováveis

- **Por que razões, e não Gbps, contra o artigo?** As máquinas são diferentes. A razão entre duas cifras na mesma máquina reduz esse efeito, mas não o elimina: a inversão contra o AES mostra que a microarquitetura importa.
- **Por que ciclos, e não tempo?** Ciclos de núcleo não dependem da frequência.
- **Por que o AES-GCM fica com chave fixa?** É o uso real, uma chave para muitos pacotes. Trocar chave e IV a cada pacote custaria 317 ciclos.
- **O OpenSSL usa VAES aqui?** Não identifiquei. A libcrypto instalada vem sem símbolos, e não verifiquei qual caminho de código ela escolhe.
- **E os dados associados?** Só medi com AAD vazio. Os testes de corretude cobrem AAD, mas não há números de desempenho.
- **E o open?** Nas versões 1 a 3, fica a até cerca de 3% do seal. No AES-GCM ele é mais barato em pacotes pequenos: em 64 bytes, 5,68 contra 6,19.
- **Por que a v2 perde para a v1 em 64 bytes?** São 6,09 contra 5,77. Ela paga as potências de H e tem só quatro blocos para aproveitá-las.
- **A v1 reproduz os números do artigo?** Reproduz a cifra do apêndice E. O GHASH do artigo era uma implementação externa que não sei qual é, e o da v1 é o direto, por isso a v1 perde mais com a autenticação do que o artigo.
- **Se trocasse a chave a cada pacote, quem ganharia?** Não medi o seal completo nesse cenário. Só a troca de chave e IV do AES-GCM custa 317 ciclos, contra 38 da troca de IV, então a vantagem dele em pacotes pequenos diminuiria.
