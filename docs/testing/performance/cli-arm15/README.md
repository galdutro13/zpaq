# ZPAQ em AArch64 · otimização da CLI após a ARM-15

19 de dezembro de 2026 · Apple M5 · macOS 27.3 · Apple clang version 21.0.0 (clang-2100.5.3.3) · uma thread

**A meta de paridade foi atingida em 14 dos 36 cenários da CLI** pelo critério nominal que usa os fatores da biblioteca publicados na ARM-15. Com a biblioteca medida novamente, foram 14 de 36. Na comparação direta entre a CLI anterior e a nova, houve 20 ganhos confirmados, 0 perdas confirmadas e 16 resultados inconclusivos.

Nos seis cenários em que a CLI já superava a biblioteca, a nova CLI alcançou o fator histórico da biblioteca em 6 e o contemporâneo em 5. Na comparação direta com a própria CLI anterior, 2 desses seis casos melhoraram e 4 ficaram inconclusivos. As faixas apresentadas adiante ainda admitem pequenas regressões.

**Com entradas de conteúdo e tamanho idênticos, a CLI atingiu o fator da biblioteca atual em 8 de 36 casos.** O protocolo original usa entradas maiores na CLI para registros e dados pseudoaleatórios. Confira o [controle por operação](mesma_entrada.csv) antes de extrapolar os ganhos.

## Principais mudanças

Nas tabelas, **c** indica compressão e **d**, descompressão. Na CLI, a razão **D/E** compara a ARM-15 com a versão otimizada. **A/E** compara o interpretador original com a versão otimizada da respectiva interface. Um fator maior que 1 indica ganho de velocidade.

Os quatro maiores ganhos incrementais da CLI ocorreram em código-fonte 2d (1,800×), código-fonte 1d (1,782×), registros 2d (1,721×), registros 1d (1,697×).

A CLI passou a atingir o fator histórico em 8 casos adicionais. As seis vantagens iniciais foram mantidas pelo mesmo critério.

Entre os 36 casos, 8 combinaram ganho confirmado sobre a CLI anterior e fator acumulado igual ou superior ao da biblioteca na ARM-15. Ao comparar separadamente as duas séries A/E com o fator publicado, 14 casos alcançaram a meta em ambas e 3 em apenas uma. Essa verificação mostra a sensibilidade à variação entre séries.

| Operação | Ganhos D/E | Inconclusivos D/E | Perdas D/E | Atingiram a meta histórica | Atingiram a biblioteca atual |
|---|---:|---:|---:|---:|---:|
| Compressão | 13 | 5 | 0 | 8 | 8 |
| Descompressão | 7 | 11 | 0 | 6 | 6 |

O fator ficou a menos de 1% da meta histórica em registros 4c (0,37%), registros 3d (0,43%), pseudoaleatórios 5d (0,84%). O percentual mede a distância relativa entre fatores. Esses casos ficam fora do total de paridade.

Com a nova medição da biblioteca, a CLI passou a atingir a meta em registros 3d e deixou de atingi-la em código-fonte 5d.

### Descompressão dos níveis 1 e 2

Os quatro casos de maior ganho usaram a leitura direta de LZ em blocos indexados. Os tempos a seguir incluem o processo completo. [Rotas observadas por nível](rotas.csv).

| Entrada | Nível | ARM-15 | CLI nova | Redução do tempo | Fator acumulado CLI | Fator acumulado biblioteca atual |
|---|---:|---:|---:|---:|---:|---:|
| Registros | 1 | 4,869 ms | 2,882 ms | 41,1% | 16,847× | 14,300× |
| Registros | 2 | 4,816 ms | 2,815 ms | 41,9% | 16,344× | 14,396× |
| Código-fonte | 1 | 4,268 ms | 2,392 ms | 43,9% | 10,096× | 11,169× |
| Código-fonte | 2 | 4,364 ms | 2,427 ms | 44,4% | 9,510× | 10,678× |

A busca LZ de nível 1 também acelerou a biblioteca. Na compressão de registros (1,201×) e de código-fonte (1,076×), a referência contemporânea já inclui esse ganho.

**Custo de memória.** Na CLI, o pico residente caiu em 14 casos, aumentou em 20 e ficou inconclusivo em 2. As medianas de diferenças por série variaram entre -6,89 e +0,42 MiB. O tempo de CPU caiu em 19 casos, com 0 aumentos confirmados e 17 resultados inconclusivos. [Análise de recursos](RECURSOS.md).

[Painel com filtros](painel.html) · [Código e validação](VALIDACAO.md) · [Reprodução](REPRODUCAO.md) · [Resultados da CLI em 128 KiB e 4 MiB](cli-1-2.csv)

## Como interpretar os números

- **A** é o interpretador de `291bc0c6ca21`. **D** é a ARM-15 de `13c4269fa14e`. A recompilação da revisão principal `6f2bd52` reproduziu os executáveis de D. **E** é a implementação avaliada neste relatório.
- **D/E** mede o ganho incremental. **A/E** mede a aceleração acumulada. São medianas de razões por par, em campanhas independentes. Os tempos em milissegundos são medianas separadas. A divisão de dois tempos arredondados pode diferir do fator.
- **Meta** compara o fator A/E da CLI com o fator A/D da biblioteca publicado na ARM-15. A coluna **Bib. A/E** registra o novo fator medido na biblioteca. Cada comparação entre interfaces é descritiva. Um fator igual ou maior não prova que o programa termine no mesmo tempo.
- O protocolo alterna a ordem dos binários. Cada série começa com um par de aquecimento descartado. Há duas séries independentes de 8 pares na CLI e 21 na biblioteca, além de um controle da referência contra ela mesma. A confirmação de ganho ou perda exige variação mediana além do ruído do controle e pelo menos 7 de 8 ou 19 de 21 pares na mesma direção em cada série. Um resultado inconclusivo pode incluir uma piora.
- A CLI inclui um processo novo, leitura, deduplicação, índice, verificação e gravação com `-t1 -s1`. A biblioteca mede o trabalho em memória. A CLI também classifica os dados antes de selecionar o método. Para os pseudoaleatórios nos níveis 1 a 4 a CLI pode armazenar o bloco sem compressão. Os arquivos compactados das duas interfaces têm estruturas diferentes.

## Preservação das seis vantagens iniciais

O ensaio principal e as repetições diretas utilizam os mesmos executáveis, entradas e arquivos compactados. A coluna de pares reúne apenas D/E, sem o controle. A faixa usa estatísticas de ordem para a mediana com proteção nominal simultânea de 95% para seis cenários pelo método de Bonferroni. É um diagnóstico que pressupõe pares independentes e identicamente distribuídos. Mudanças de carga e temperatura podem violar essa hipótese. A decisão individual de cada campanha continua disponível em [preservacao.csv](preservacao.csv).

| Entrada | Nível e operação | CLI A/D | Bib. A/D | D/E principal | D/E conjunto | Faixa conjunta | Vitórias |
|---|---|---:|---:|---:|---:|---:|---:|
| Registros | 3c | 2,363× | 2,052× | 1,049× | 1,047× | 1,030× a 1,064× | 38/48 |
| Registros | 4d | 3,195× | 2,605× | 1,030× | 1,038× | 1,030× a 1,053× | 48/48 |
| Registros | 5d | 3,254× | 3,062× | 1,000× | 1,001× | 0,982× a 1,024× | 25/48 |
| Código-fonte | 4c | 2,424× | 2,283× | 0,988× | 1,000× | 0,972× a 1,013× | 24/48 |
| Código-fonte | 4d | 2,216× | 2,089× | 0,995× | 0,997× | 0,992× a 1,006× | 21/48 |
| Código-fonte | 5d | 2,488× | 2,416× | 0,999× | 0,999× | 0,996× a 1,002× | 20/48 |

### Estabilidade das medições

Em código-fonte 5d, o fator da CLI foi 2,476×. A biblioteca havia registrado 2,416× e agora registrou 2,555×. Na comparação direta com a ARM-15, o fator da CLI foi 0,999× e o da biblioteca foi 0,999×. A ordem dos fatores acumulados pode mudar entre campanhas mesmo quando as diferenças diretas ficam dentro do ruído.

**Controle adicional de código-fonte no nível 5.** Após observar a mudança de ordem na descompressão, repetimos exclusivamente a comparação A/E desse caso com as mesmas entradas e executáveis. A CLI registrou 2,484× e a biblioteca registrou 2,378×. Essa verificação exploratória está em `Fonte5d` no pacote e permanece fora dos totais originais.

Na rodada principal houve medianas abaixo de 1× entre as seis vantagens iniciais em código-fonte 4c (0,988×), código-fonte 4d (0,995×), código-fonte 5d (0,999×).

As duas repetições cobriram os 36 cenários da CLI. Entre as 72 decisões adicionais, houve 29 ganhos, 0 perdas e 43 resultados inconclusivos. A classificação da rodada principal foi mantida. [Detalhes por repetição](repeticoes.csv).

Nos seis cenários acompanhados, a mediana conjunta de 48 pares por cenário variou de 0,997× a 1,047×. Ficaram abaixo de 1× em termos nominais código-fonte 4d (0,997×), código-fonte 5d (0,999×). As faixas ainda admitem piora em registros 5d, código-fonte 4c, código-fonte 4d, código-fonte 5d.

A maior alta do tempo ainda compatível com a faixa conjunta entre os seis casos foi de 2,84% em código-fonte 4c. O limite superior quantifica a incerteza da estimativa.

Na matriz completa, 12 dos 36 cenários tiveram ganho confirmado nas três campanhas diretas. Nenhuma repetição substitui uma rodada anterior.

Na descompressão de registros e código-fonte dos níveis 1 e 2, a nova CLI foi mais rápida em 192 dos 192 pares comparáveis.

**c** indica compressão e **d** indica descompressão. No quadro de tempos, D e E provêm do mesmo ensaio incremental.

## Registros

CLI com 1.048.576 bytes e biblioteca com 524.288 bytes.

| Caso | D (ms) | E (ms) | CLI D/E | Decisão D/E | CLI A/E | Bib. A/D | Bib. A/E | Meta |
|---|---:|---:|---:|---|---:|---:|---:|---|
| 0c | 4,028 | 3,402 | 1,166× | Ganho | 1,281× | 1,138× | 1,134× | Sim |
| 0d | 2,326 | 2,362 | 0,993× | Inconclusivo | 1,029× | 4,342× | 4,761× | Não |
| 1c | 9,150 | 7,478 | 1,231× | Ganho | 1,533× | 1,628× | 1,957× | Não |
| 1d | 4,869 | 2,882 | 1,697× | Ganho | 16,847× | 13,304× | 14,300× | Sim |
| 2c | 24,761 | 23,944 | 1,033× | Ganho | 1,798× | 1,872× | 1,868× | Não |
| 2d | 4,816 | 2,815 | 1,721× | Ganho | 16,344× | 13,800× | 14,396× | Sim |
| 3c | 47,463 | 45,205 | 1,049× | Ganho | 2,465× | 2,052× | 2,068× | Sim |
| 3d | 44,796 | 43,704 | 1,028× | Ganho | 3,426× | 3,441× | 3,419× | Não |
| 4c | 47,600 | 45,315 | 1,052× | Ganho | 2,415× | 2,424× | 2,433× | Não |
| 4d | 44,837 | 43,534 | 1,030× | Ganho | 3,361× | 2,605× | 2,605× | Sim |
| 5c | 490,251 | 492,111 | 1,008× | Inconclusivo | 3,700× | 3,523× | 3,548× | Sim |
| 5d | 631,691 | 675,764 | 1,000× | Inconclusivo | 3,246× | 3,062× | 3,232× | Sim |

## Código-fonte

CLI com 475.717 bytes e biblioteca com 475.717 bytes.

| Caso | D (ms) | E (ms) | CLI D/E | Decisão D/E | CLI A/E | Bib. A/D | Bib. A/E | Meta |
|---|---:|---:|---:|---|---:|---:|---:|---|
| 0c | 2,915 | 2,630 | 1,119× | Ganho | 1,211× | 1,135× | 1,137× | Sim |
| 0d | 2,197 | 2,146 | 1,006× | Inconclusivo | 0,984× | 4,104× | 4,046× | Não |
| 1c | 6,140 | 5,614 | 1,098× | Ganho | 1,525× | 1,674× | 1,820× | Não |
| 1d | 4,268 | 2,392 | 1,782× | Ganho | 10,096× | 10,952× | 11,169× | Não |
| 2c | 18,722 | 18,313 | 1,023× | Inconclusivo | 1,608× | 1,680× | 1,673× | Não |
| 2d | 4,364 | 2,427 | 1,800× | Ganho | 9,510× | 10,732× | 10,678× | Não |
| 3c | 32,225 | 30,503 | 1,056× | Ganho | 2,086× | 2,064× | 2,069× | Sim |
| 3d | 31,683 | 31,029 | 1,016× | Ganho | 2,849× | 2,892× | 2,898× | Não |
| 4c | 112,991 | 114,480 | 0,988× | Inconclusivo | 2,569× | 2,283× | 2,298× | Sim |
| 4d | 103,314 | 103,884 | 0,995× | Inconclusivo | 2,241× | 2,089× | 2,106× | Sim |
| 5c | 270,423 | 267,484 | 1,034× | Inconclusivo | 3,291× | 3,209× | 3,114× | Sim |
| 5d | 288,056 | 290,296 | 0,999× | Inconclusivo | 2,476× | 2,416× | 2,555× | Sim |

## Pseudoaleatórios

CLI com 524.288 bytes e biblioteca com 262.144 bytes.

| Caso | D (ms) | E (ms) | CLI D/E | Decisão D/E | CLI A/E | Bib. A/D | Bib. A/E | Meta |
|---|---:|---:|---:|---|---:|---:|---:|---|
| 0c | 2,922 | 2,587 | 1,129× | Ganho | 1,214× | 1,135× | 1,127× | Sim |
| 0d | 2,023 | 2,072 | 0,974× | Inconclusivo | 0,974× | 3,900× | 4,091× | Não |
| 1c | 2,899 | 2,553 | 1,129× | Ganho | 1,216× | 5,564× | 5,720× | Não |
| 1d | 2,017 | 2,024 | 0,992× | Inconclusivo | 1,012× | 210,136× | 207,987× | Não |
| 2c | 2,893 | 2,566 | 1,129× | Ganho | 1,213× | 8,482× | 8,494× | Não |
| 2d | 2,081 | 2,072 | 1,009× | Inconclusivo | 1,005× | 190,470× | 195,156× | Não |
| 3c | 2,930 | 2,611 | 1,130× | Ganho | 1,216× | 2,560× | 2,561× | Não |
| 3d | 2,038 | 2,049 | 0,993× | Inconclusivo | 1,008× | 2,139× | 2,142× | Não |
| 4c | 2,989 | 2,599 | 1,146× | Ganho | 1,214× | 2,157× | 2,159× | Não |
| 4d | 2,036 | 2,054 | 0,988× | Inconclusivo | 1,009× | 1,710× | 1,726× | Não |
| 5c | 244,507 | 242,957 | 0,998× | Inconclusivo | 3,924× | 4,577× | 4,235× | Não |
| 5d | 358,913 | 352,587 | 0,989× | Inconclusivo | 2,917× | 2,942× | 3,102× | Não |

## Controle com a mesma entrada

A CLI igualou ou superou o fator A/E da biblioteca em **8 de 36** comparações com os mesmos bytes de entrada. Os casos de registros e pseudoaleatórios foram repetidos com os tamanhos da biblioteca. O código-fonte já era idêntico nas medições principais. A verificação usou o SHA-256 de cada entrada. A seleção de método e os arquivos compactados continuam específicos de cada interface. A [tabela do controle](mesma_entrada.csv) traz os tempos e os tamanhos.

| Caso | Registros CLI | Biblioteca | Fontes CLI | Biblioteca | Aleatórios CLI | Biblioteca |
|---|---:|---:|---:|---:|---:|---:|
| 0c | 1,212× | 1,134× | 1,211× | 1,137× | 1,125× | 1,127× |
| 0d | 1,008× | 4,761× | 0,984× | 4,046× | 0,985× | 4,091× |
| 1c | 1,187× | 1,957× | 1,525× | 1,820× | 1,092× | 5,720× |
| 1d | 12,345× | 14,300× | 10,096× | 11,169× | 1,006× | 207,987× |
| 2c | 1,771× | 1,868× | 1,608× | 1,673× | 1,092× | 8,494× |
| 2d | 11,138× | 14,396× | 9,510× | 10,678× | 0,994× | 195,156× |
| 3c | 2,390× | 2,068× | 2,086× | 2,069× | 1,129× | 2,561× |
| 3d | 3,239× | 3,419× | 2,849× | 2,898× | 0,990× | 2,142× |
| 4c | 2,384× | 2,433× | 2,569× | 2,298× | 1,135× | 2,159× |
| 4d | 3,256× | 2,605× | 2,241× | 2,106× | 0,994× | 1,726× |
| 5c | 3,530× | 3,548× | 3,291× | 3,114× | 4,199× | 4,235× |
| 5d | 3,021× | 3,232× | 2,476× | 2,555× | 2,902× | 3,102× |

Na descompressão de registros pelo nível 1, a CLI passou de 16,847× com 1 MiB a 12,345× com 512 KiB. A biblioteca teve 14,300× com 512 KiB. Esses números ilustram a sensibilidade do fator ao tamanho dos dados e à parcela fixa do trabalho por arquivo.

Foi feita uma comparação direta entre a CLI anterior e a nova nos 24 casos de tamanho alterado. Houve 14 ganhos, 0 perdas e 10 resultados inconclusivos. Incluindo os 12 casos de código-fonte já medidos na rodada principal, houve 20 ganhos, 0 perdas e 16 resultados inconclusivos na matriz de tamanhos da biblioteca. As colunas `cli_DE_` da tabela de controle contêm os fatores, tempos e decisões.

## Quanto pesa iniciar a CLI

Em 41 amostras de E, executar a CLI sem argumentos e imprimir a ajuda consumiu 1,304 ms na mediana. Extrair um arquivo vazio consumiu 1,563 ms. Para a CLI igualar o fator de 210,136× na descompressão de pseudoaleatórios do nível 1 com o tempo mediano de A, precisaria concluir em aproximadamente 10,4 µs. São referências de escala. Nenhum custo foi subtraído dos ensaios. [Amostras do diagnóstico](partida.csv).

## Conferência e reprodução

A auditoria independente verificou 4176 pares medidos e 2088 pares de controle nas duas campanhas principais. Os 72 cenários por campanha preservaram os hashes dos dados de entrada e dos arquivos de referência da ARM-15. Os ensaios usaram alimentação externa.

[Comparação detalhada](comparacao.csv) · [Tempo, CPU e memória](recursos.csv) · [Auditoria](auditoria.json) · [Medições e scripts](medicoes.zip)

Árvore de código de E antes dos arquivos de resultados em `6027b9d217c0ca87d13501cb0b1ced3c5a587d16`. A fotografia de medição foi criada com um índice Git separado. Os identificadores a seguir permitem conferir os executáveis de CLI.

| Variante | SHA-256 |
|---|---|
| A | `21a09b82d888febd03f7a607d543802c3390a9e7fa2be6be1cf878f47931f26c` |
| D | `7f4ab4928c99cb2c7960391fc3deff328d32cf8c46f05434de4bc7fba458f987` |
| E | `652854cb0b53eea2d0ab52b1b178e5e588ee7ab1d5feef585d7aa82ab6d54130` |
