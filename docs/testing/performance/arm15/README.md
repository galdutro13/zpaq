# ZPAQ em AArch64 · resultados da ARM-15

19 de dezembro de 2026 · Apple M5 · macOS 27.3 arm64 · Apple Clang 21.0.0 · uma thread na matriz principal

**Meta não atingida.** A versão completa foi mais rápida em **63 dos 72 cenários**, incluindo **11 com pelo menos 5×**. Em 9 casos, as séries não autorizam concluir que houve mudança. Não houve perda confirmada em A/D. A regra de 5× para todas as entradas foi atendida em **2 das 24 combinações** de interface, nível e operação.

O maior fator foi **210,14×** em Biblioteca · descompressão · nível 1 · aleatórios. A mediana de tempo passou de 17,408 ms para 0,083 ms. A menor mediana pareada foi 0,983× em CLI · descompressão · nível 2 · aleatórios (inconclusivo). A decisão vem dos pares de cada série, antes do arredondamento.

**Compatibilidade aprovada nos ensaios executados.** A candidata passou pelos contratos, leitura cruzada, testes de estado, cobertura e sanitizadores. O código permanece optativo na branch local `codex/jit-aarch64-zpaq`. A atribuição de desempenho tem evidência incompleta.

## Leitura dos resultados

A é o interpretador original em `291bc0c`. B habilita o JIT AArch64. C habilita as melhorias nativas de C++. D reúne as duas famílias na revisão `13c4269`. O fator A/D divide o tempo de A pelo de D em cada par. Por exemplo, 2× corresponde à metade do tempo. **A/D mede o conjunto**. Os contrastes para isolar o JIT são A/B e C/D.

| Interface | Operação | ≥5× | Demais ganhos | Inconclusivos | Perdas | Menor fator | Maior fator |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| CLI | Compressão | 0 | 16 | 2 | 0 | 1,06× | 4,16× |
| CLI | Descompressão | 4 | 7 | 7 | 0 | 0,98× | 9,83× |
| Biblioteca | Compressão | 1 | 17 | 0 | 0 | 1,14× | 8,48× |
| Biblioteca | Descompressão | 6 | 12 | 0 | 0 | 1,71× | 210,14× |

**Legenda** · ★ indica 5× confirmado nas duas séries. Um fator sem sinal indica ganho confirmado sem comprovação do limiar de 5×. O sinal ? identifica uma medição inconclusiva e ↓ uma perda confirmada. O mínimo é o menor fator das três entradas. A última coluna exige unanimidade para confirmar ganho nas três.

## CLI · tempo de ponta a ponta

A CLI inclui criação do processo, análise, índice, deduplicação, verificação e disco, com `-t1 -s1`. Foram usados registros de 1 MiB, 475.717 bytes de código-fonte e 512 KiB de bytes pseudoaleatórios.

| Operação | Nível | Registros | Fontes | Aleatórios | Mínimo | Conjunto |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Compressão | 0 | 1,12× | 1,09×? | 1,06× | 1,06× | Inconclusivo em parte |
| Compressão | 1 | 1,26× | 1,39× | 1,06× | 1,06× | Ganho nas três |
| Compressão | 2 | 1,75× | 1,56× | 1,06×? | 1,06× | Inconclusivo em parte |
| Compressão | 3 | 2,36× | 1,93× | 1,07× | 1,07× | Ganho nas três |
| Compressão | 4 | 2,32× | 2,42× | 1,07× | 1,07× | Ganho nas três |
| Compressão | 5 | 3,46× | 3,21× | 4,16× | 3,21× | Ganho nas três |
| Descompressão | 0 | 1,02×? | 1,01×? | 1,01×? | 1,01× | Inconclusivo em parte |
| Descompressão | 1 | 9,83×★ | 5,66×★ | 1,00×? | 1,00× | Inconclusivo em parte |
| Descompressão | 2 | 9,36×★ | 5,68×★ | 0,98×? | 0,98× | Inconclusivo em parte |
| Descompressão | 3 | 3,24× | 2,71× | 1,02×? | 1,02× | Inconclusivo em parte |
| Descompressão | 4 | 3,20× | 2,22× | 1,01×? | 1,01× | Inconclusivo em parte |
| Descompressão | 5 | 3,25× | 2,49× | 2,89× | 2,49× | Ganho nas três |

## Biblioteca · operação em memória

A biblioteca mede `compressBlock` e `decompress` com entrada já disponível, incluindo a inicialização, a saída e a primeira compilação. Os registros têm 512 KiB, as fontes têm 475.717 bytes e os bytes pseudoaleatórios têm 256 KiB. No nível 0 cada processo executa 16 operações com estado novo e informa a média por operação.

| Operação | Nível | Registros | Fontes | Aleatórios | Mínimo | Conjunto |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Compressão | 0 | 1,14× | 1,14× | 1,14× | 1,14× | Ganho nas três |
| Compressão | 1 | 1,63× | 1,67× | 5,56× | 1,63× | Ganho nas três |
| Compressão | 2 | 1,87× | 1,68× | 8,48×★ | 1,68× | Ganho nas três |
| Compressão | 3 | 2,05× | 2,06× | 2,56× | 2,05× | Ganho nas três |
| Compressão | 4 | 2,42× | 2,28× | 2,16× | 2,16× | Ganho nas três |
| Compressão | 5 | 3,52× | 3,21× | 4,58× | 3,21× | Ganho nas três |
| Descompressão | 0 | 4,34× | 4,10× | 3,90× | 3,90× | Ganho nas três |
| Descompressão | 1 | 13,30×★ | 10,95×★ | 210,14×★ | 10,95× | ≥5× nas três |
| Descompressão | 2 | 13,80×★ | 10,73×★ | 190,47×★ | 10,73× | ≥5× nas três |
| Descompressão | 3 | 3,44× | 2,89× | 2,14× | 2,14× | Ganho nas três |
| Descompressão | 4 | 2,60× | 2,09× | 1,71× | 1,71× | Ganho nas três |
| Descompressão | 5 | 3,06× | 2,42× | 2,94× | 2,42× | Ganho nas três |

## Extração na CLI nos níveis 1 e 2

A ARM-14.12 podia compilar PCOMP perto do fim de uma leitura de 16 KiB. A ARM-14.13 ajustou a estimativa de trabalho restante. A validação final conferiu que não ocorre essa publicação tardia nas amostras pequenas e que o processamento em lote continua ativo nos arquivos mistos de 4 MiB.

| Ensaio | Referência | Nível 1 | Nível 2 |
| --- | ---: | ---: | ---: |
| 128 KiB de registros | ARM-13 | 1,14× | 1,15× |
| 128 KiB, repetição | ARM-13 | 1,16× | 1,14× |
| 128 KiB de registros | ARM-14.12 | 1,38× | 1,38× |
| 4 MiB mistos | ARM-13 | 1,52× | 1,43× |
| 4 MiB mistos | ARM-14.12 | 0,96×? | 0,99×? |

A candidata não apresentou perda confirmada nesses dez contrastes dirigidos. Resultados inconclusivos continuam em aberto.

## Origem dos ganhos

Dos 288 cenários adicionais de atribuição, **228 seguiram o protocolo completo por cenário**, 60 tiveram amostra exploratória e 0 ficaram sem medição. O limite de 60 minutos na retomada restringiu o número de repetições auxiliares. A matriz principal manteve todas as repetições. As amostras exploratórias ficam fora das decisões.

| Contraste | Efeito medido | Formais | ≥5× | Demais ganhos | Inconclusivos | Perdas | Exploratórios | Pendentes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| A/B | JIT sobre a base | 60 | 9 | 22 | 29 | 0 | 12 | 0 |
| A/C | Rotinas nativas sem JIT | 60 | 2 | 46 | 12 | 0 | 12 | 0 |
| C/D | JIT com rotinas nativas | 54 | 2 | 22 | 30 | 0 | 18 | 0 |
| B/D | Rotinas nativas com JIT | 54 | 3 | 25 | 26 | 0 | 18 | 0 |

As comparações são diretas. As medianas de contrastes distintos não se multiplicam. O JIT esteve ativo em 40 das 72 células de D. No nível 0 o conteúdo é armazenado diretamente. Na CLI, o classificador também escolheu armazenamento direto para os dados aleatórios dos níveis 1 a 4. A biblioteca recebe o método numérico sem essa classificação da CLI.

## Protocolo e escopo

Cada célula teve controle A/A e duas séries A/D com ordem alternada AB e BA. Um par de aquecimento BA ficou fora de cada série. Foram 8 pares úteis na CLI e 21 na biblioteca por série. A auditoria independente recalculou 2.088 pares comparativos, 1.044 pares de controle e conferiu 216 aquecimentos. Houve 0 tentativas reiniciadas por interferência. Todas as extrações usaram o arquivo gerado por A.

Cada série precisa de redução mediana de tempo maior que a mediana da variação absoluta no controle e 7 vitórias em 8 ou 19 em 21. Para 5×, exige-se também mediana ≥5 e essa mesma contagem de pares com fator ≥5. A regra de perda usa a direção oposta. O ganho da operação nas três entradas exige aprovação de cada uma delas.

Os valores valem para estas entradas, máquina e versões. Medições de uma interface não servem de denominador para a outra. Os resultados não comparam arquiteturas diferentes. O alvo padrão de compilação foi preservado. Para testar a versão completa no macOS arm64, use `make CXX=clang++ check-jit-a64 A64_JIT=1 A64_NATIVE=1` em uma cópia limpa.

A planilha [principal.csv](principal.csv) reúne tempos, fatores, percentis, vitórias, ordem, CPU, RSS, vazão, tamanho e hashes. [decisoes.csv](decisoes.csv) consolida as 24 decisões. [atribuicao.csv](atribuicao.csv) identifica a amostra de cada contraste. [cli-1-2.csv](cli-1-2.csv) reúne a reprodução da regressão e as comparações com a correção.

**Coletas interrompidas.** O limite interno de cronometragem preservou tempo para reproduzir as tabelas e verificar a entrega. O cálculo excluiu integralmente as tentativas incompletas (`RetomadaBD5`). As observações parciais continuam guardadas nos registros locais. A tabela usa apenas blocos encerrados e conferidos.

## Como interpretar os maiores fatores

Os dois maiores fatores estão na extração dos dados aleatórios de 256 KiB da biblioteca. Os dois seletores de compilação habilitam em conjunto um tratamento específico do pós-processador lazy2. A política adaptativa usa uma rotina C++ para transferir longos trechos literais e pode evitar por completo a publicação de código nativo. Os contadores de D registraram 262.112 literais no nível 1 e 262.071 no nível 2, com zero símbolos ou bits executados pelo JIT nos dois cenários.

| Nível | A em ms | D em ms | A/D | A/B | A/C | C/D | B/D |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 17,408 | 0,0825 | 210,14×★ | 11,79×★ | 3,25× | 67,76×★ | 14,04×★ |
| 2 | 17,608 | 0,0921 | 190,47×★ | 12,48×★ | 3,22× | 64,32×★ | 14,25×★ |

Esses fatores descrevem o desempenho do caminho combinado. O ganho de habilitar uma opção inclui as especializações que dependem dela. Por isso um resultado alto em C/D, por si só, não mede a velocidade de execução de instruções geradas. Na CLI, o classificador tomou outro caminho para esses dados.

### Medianas acima de 5× sem confirmação do limiar

Uma mediana acima de 5× não basta quando faltam vitórias individuais em uma das séries. A contagem abaixo considera apenas os pares com fator de pelo menos 5×.

| Cenário | Mediana | Série 1 | Série 2 | Mínimo por série |
| --- | ---: | ---: | ---: | ---: |
| Biblioteca · compressão · nível 1 · aleatórios | 5,56× | 18/21 | 17/21 | 19 |

### Amostras exploratórias de atribuição

A grade principal A/D está completa nos seis níveis. Nos contrastes abaixo, o saldo de tempo antes de cada bloco determinou a amostra. Cada série exploratória teve um par de aquecimento descartado e um par em cada ordem. Esses fatores são descritivos. Nenhum deles decide ganho, perda ou 5×. Quando um bloco ganhou uma repetição integral, a tabela de decisão usa apenas essa repetição e preserva a coleta curta nos registros.

| Par | Nível | Interface | Cenários | Controle próprio | Séries comparativas | Pares por série |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| A/B | 5 | CLI | 6 | Não | 2 | 2 |
| A/B | 5 | Biblioteca | 6 | Não | 2 | 2 |
| A/C | 5 | CLI | 6 | Não | 2 | 2 |
| A/C | 5 | Biblioteca | 6 | Não | 2 | 2 |
| B/D | 4 | Biblioteca | 6 | Sim | 2 | 2 |
| B/D | 5 | CLI | 6 | Não | 1 | 2 |
| B/D | 5 | Biblioteca | 6 | Não | 1 | 2 |
| C/D | 4 | Biblioteca | 6 | Sim | 2 | 2 |
| C/D | 5 | CLI | 6 | Não | 2 | 2 |
| C/D | 5 | Biblioteca | 6 | Não | 2 | 2 |

## Correções e validação

O UBSan detectou um produto com sinal fora da faixa de 32 bits no treinamento dos modelos CM e SSE. A correção de `Predictor::train` em `13c4269` define o resultado módulo 2³² e preserva os bits do contador. O teste de limite zero compara 65.536 atualizações de cada modelo com uma referência de 64 bits.

O teste `batch.cpp` também passou a conferir a ausência de código publicado na política 0, que força o interpretador. As políticas com JIT mantêm a verificação da entrada nativa. A bateria cobre 39 testes da base, os contratos da biblioteca, o cabeçalho histórico, a execução cruzada e testes adicionais em AArch64. A cobertura do backend no anfitrião foi de 95,56% das linhas e 88,79% dos ramos. ASan, UBSan e TSan cobrem o código compilado. Para o código gerado há verificações próprias de estado, memória, ABI e execução.

Na matriz principal o tempo de CPU caiu em 64 cenários. O pico de RSS aumentou em 59, incluindo os 40 com atividade de código gerado observada em uma execução de diagnóstico. A opção permanece explícita. O RSS mede o processo inteiro e pode incluir alterações em cópias, buffers, tabelas e código residente.

## Dados para reprodução

O arquivo [medicoes.zip](medicoes.zip) guarda a matriz principal, os contrastes diretos e os controles desta rodada. A coluna `B_ms` dos resumos brutos designa a segunda variante de cada par. A cópia [auditoria.json](auditoria.json) registra as assinaturas e a conferência independente de A/D. Em [recursos.csv](recursos.csv) estão CPU, memória e tempo dos contrastes formais.

Extraia o ZIP em uma pasta nova. Para refazer o cálculo de A/D, use a revisão `13c4269` em uma árvore separada e execute `python3 tests/aarch64/summarize.py CAMINHO/RetomadaAD --main` sobre uma cópia dos registros. O resultado inclui os fatores de cada série e o resumo de todos os pares válidos. A revisão da entrega contém também o ajuste no observador da política 0, que preserva o código dos executáveis de produção.
