# Modernização do ZPAQ 7.15 em C++14

Validação local em 18 de dezembro de 2026. A comparação de desempenho usa os fontes modulares de `519f83ccac5e9fac17032bff8f46070937094e6d` como A e a árvore local modernizada como B. A referência para a CLI, o formato e o cabeçalho antigo continua sendo `9ab539f644e364f0d92e2918b90ce2534c75653f`.

**Resultado.** Os 26 casos Python e os três executáveis de contrato passaram, inclusive sob os sanitizadores. As duas séries completas mediram redução de 8,94% a 10,98% no tempo de extração com `00` e de 14,57% a 20,68% na inserção isolada de registros no índice. A redução de tempo não se estendeu de forma conclusiva a todas as operações.

[Resultados por cenário](comparison.csv) · [Diagnóstico de extração](extract/comparison.csv) · [Cobertura](coverage.json) · [Reprodução](#reprodução-local)

## Decisões de implementação

| Oportunidade | Decisão e motivo | Verificação |
|---|---|---|
| Versão do padrão | O Makefile aplica `-std=c++14` inclusive quando os sanitizadores substituem `CXXFLAGS`. Os consumidores da libzpaq usam C++11. | Compilação limpa e `check-api` com o cabeçalho de 7.15 |
| Máximo de memória | Comparar e atualizar `maxMemory` na mesma seção crítica. A operação de descompressão segue fora dela. | [Corrida na referência](race-before.txt), ThreadSanitizer e [recuperação parcial](../../../tests/regression/test_concurrency.py) |
| Permissões e encerramento | Reavaliar contador e cancelamento sob o mutex após cada despertar. Cancelar esperas e aguardar as threads se a criação do grupo ou a produção falhar. | Despertar simulado, oito consumidores para três permissões, interrupção do produtor e limite de tempo |
| Fila | Manter `2 × N − 1` posições fixas, no máximo N compressões ativas, uma escrita ordenada e um marcador final por posição. Usar `std::thread`, `std::mutex`, `std::unique_lock` e `std::lock_guard`. | Vários ciclos de fila com dados repetidos, comparação byte a byte, encerramento e testes instrumentados |
| Extração | A chamadora assume um dos N trabalhadores quando não há streaming selecionado. Evita criar uma thread e abrir um leitor ocioso. Streaming mantém a leitura sequencial na chamadora. | Um e três trabalhadores, streaming, erros parciais e medições de memória |
| Propriedade | `FileHandle` fecha arquivos por escopo e transfere o descritor à restauração de atributos. AES usa `std::make_unique`. Diretórios Unix têm um único proprietário. A cauda do buffer de saída exige fechamento explícito. | [Contratos internos](../../../tests/contract/archive.cpp), arquivos multipartes criptografados, falha de abertura, exceção, fechamento repetido e descritores |
| Tipos e inicialização | Inicializadores de membros substituem inicializações manuais e o apagamento de `Version` com `memset`. Estados usam enumerações com escopo. Os hashes de senhas usam `std::array`. Bloqueia-se a cópia de objetos com ponteiros internos ou iteradores próprios. | Valores iniciais, posições reservadas, restrições estáticas de cópia e movimento |
| Leitura do índice | Transferir chave e registro no último uso. Conservar `std::map`, a ordem dos nomes e a substituição por registros de exclusão. Construir blocos, fragmentos e versões diretamente nos vetores. | [Histórico com chaves longas](../../../tests/regression/test_index.py), verificação de todos os campos e contagem de alocações |
| Listagem | Contar entradas vigentes durante a soma de tamanhos e reservar o vetor de iteradores. Uma listagem comum evita reservar espaço para registros apagados. | Ordenação, listagem corrente, `-all` e pico de memória |
| Alinhamento | Usar `std::align` a partir do segundo byte da região obtida por `calloc`. Preservar o deslocamento positivo de 1 a 64, os zeros, a verificação de tamanho e o endereço para liberar a região. | [Consumidor público](../../../tests/contract/library.cpp) com elementos de 8, 16, 32 e 64 bits, realocações, tamanho zero e estouro |
| Contratos da biblioteca | Declarar sobrescritas, impedir cópias de armazenamento exclusivo e verificar as larguras inteiras em compilação. Restringir `final` a leitores privados e `noexcept` a operações simples. | Consumidores com os dois cabeçalhos, símbolos externos e propagação pelo callback `libzpaq::error` |
| Descompressão | Uma lambda genérica de C++14 mantém um único laço de leitura. Depois de interpretar o cabeçalho, a chamada escolhe a saída direta ou o pós-processador. A saída direta continua usando `ZPAQL::outc`, inclusive no fim de segmento. | Estados de `PostProcessor`, leitura parcial com 0, 1 e 17 bytes em 19 configurações, checksums e extração multibloco |
| Relógio | `steady_clock` mede duração e estimativa de progresso. Datas de arquivos e histórico continuam no relógio de calendário. | Caracterização da CLI e teste de progresso |

Permanecem os algoritmos, o formato binário, a troca de buffers por `StringBuffer::swap`, as tabelas, os arquivos de referência e o código de `divsufsort`. O [mapa de módulos](../../architecture/README.md) detalha as dependências. A [matriz de comportamentos](../../behavior/README.md) relaciona os cenários aos testes.

## Correção e validação

A versão modular inicial passou nos 23 testes Python e nos dois executáveis de contrato disponíveis na época. Os novos casos de regressão foram exercitados antes das mudanças em produção. A extração de 5 MiB em vários blocos, com três threads, reproduziu no ThreadSanitizer a leitura e a gravação concorrentes da linha 71 de `extract_jobs.cpp` em `519f83c`. Mesmo com o alerta, os bytes restaurados coincidiam. A verificação funcional isolada não detectava essa disputa.

Na recuperação com checksum inválido, duas das três entradas são restauradas e a CLI retorna 1. A referência serial registra `5.447 MB` de memória máxima estimada para um bloco. O teste exige esse valor com uma e três threads. Essa estimativa da libzpaq é diferente do pico de memória residente do processo medido nos benchmarks.

A espera vulnerável a um despertar sem permissão foi identificada por inspeção. O contrato `spuriousWakeup` simula o retorno de uma espera com o mutex readquirido e exige uma segunda espera. Em uma cópia isolada, trocar o `while` por `if` fez o contrato falhar com `spurious wake consumed a permit`. O teste com uma variável de condição real também verifica que apenas três de oito esperas recebem permissão, mesmo após acordar todos os participantes para cancelamento.

| Verificação | Resultado observado |
|---|---|
| `make check` | 6 testes de caracterização, 13 de regressão, 4 de contrato da CLI e 3 de compatibilidade. Os três executáveis C++ passaram. |
| `make check-api` | O consumidor C++11 compilado com o cabeçalho de `9ab539f` foi ligado à biblioteca atual e executado. O mesmo consumidor passa com o cabeçalho novo em `make check-contract`. |
| `make coverage-reference` | O teste legado, os 26 testes Python aplicáveis e o consumidor público passaram em 7.15. [Cobertura da referência](coverage-7.15.json) |
| `make check-sanitize` e `make check-tsan` | Suíte completa em compilações distintas. Nenhum diagnóstico de ASan, UBSan ou TSan nos cenários executados. |
| [Matriz adicional multibloco](../../../tests/compatibility/large_archives.py) | 24 arquivos produzidos e 48 leituras cruzadas com a referência 7.15, métodos `00` a `50`, streaming e uma variante criptografada. Os sete cenários determinísticos produziram os mesmos bytes com uma, duas ou quatro threads. |
| Repetições com TSan | 25 execuções extras do contrato interno e 10 da dupla de testes de concorrência, todas aprovadas. |
| `-DDEBUG` | Os contratos internos e públicos atuais e os três novos testes Python passaram com as asserções ativadas. |
| Avisos e símbolos | Produção e contratos atuais passaram com `-Wall -Wextra -Werror`. Os 112 símbolos externos fortes da biblioteca modular continuam presentes, sem acréscimos nesse conjunto. A emissão de símbolos fracos de funções inline pode variar. |
| Instalação temporária | Compilação limpa, suíte completa, instalação com `DESTDIR`, comparação dos bytes e dos modos 0755 do executável e 0644 do manual. O executável instalado leu um arquivo de referência. |

A comparação cruzada de arquivos cobre os quatro pares de escritor e leitor, métodos de 0 a 5, streaming e atualizações alternadas com e sem chave. A regressão de índices também testa multipartes criptografados. A suíte exige os bytes determinísticos, os resultados esperados nos dois canais, os códigos de saída e os efeitos persistentes. Para arquivos com salt aleatório, verifica leitura, conteúdo e metadados.

### Cobertura LLVM

| Área | Linhas | Ramos | Funções |
|---|---:|---:|---:|
| Aplicação e arquivamento | 2.256/2.408 · 93,69% | 1.356/1.694 · 80,05% | 122/123 · 99,19% |
| libzpaq | 3.020/3.268 · 92,41% | 1.694/2.048 · 82,71% | 206/207 · 99,52% |
| divsufsort | 787/1.207 · 65,20% | 526/1.036 · 50,77% | 30/37 · 81,08% |

A [medição atual](coverage.json) supera os pisos de 80% de linhas e 65% de ramos em cada área própria. O cálculo mantém os cabeçalhos e os ramos não executados. A [medição anterior](../final.json) usava a suíte menor e a organização de `519f83c`. Os inventários de linhas, funções e ramos sem execução são produzidos em `build/coverage/uncovered.txt`. Os relatórios HTML ficam em `build/coverage/html`.

## Desempenho

### Protocolo

Mac17,3 com Apple M5, 10 núcleos, 32 GiB, macOS 27.3 ARM64, alimentação pela rede elétrica, Apple Clang 21.0.0, GNU Make 3.81 e Python 3.13.13. Ambas as versões foram compiladas em diretórios novos no mesmo volume, com `-std=c++14 -O3 -march=native -Dunix -DNOJIT -pthread`. Os binários medidos não têm instrumentação de testes. Cada série registra carga inicial e final, compilador, opções, revisão, hashes dos fontes, executáveis, entradas e comandos. O horário está em UTC.

1. Gerar os dados com semente 715, nomes relativos, datas fixas, arquivos 0644, diretórios 0755, `LC_ALL=C` e `TZ=UTC`. Aquecer as duas variantes, sem limpar o cache global.
2. Executar uma série de controle A/A e duas séries A/B. Alternar AB e BA em oito pares por cenário da CLI e 21 por cenário isolado do índice. Cada cenário começa com um par de aquecimento excluído dos cálculos. No índice, cada processo também faz três leituras de aquecimento antes de cronometrar a quarta.
3. Preparar cada destino de extração vazio e cada atualização a partir de uma cópia independente. Na CLI, medir do início do processo até o retorno, com `perf_counter_ns` e `wait4`. A CPU soma tempo de usuário e de sistema. O pico de RSS em bytes no macOS foi conferido com `/usr/bin/time -l`. As saídas são redirecionadas da mesma forma. Não há compilações, sanitizadores ou outras medições simultâneas.
4. Fora do cronômetro, conferir código de saída, SHA-256 do arquivo ou da árvore restaurada, datas, permissões e mensagens por canal. A listagem é comparada na ordem produzida. O benchmark normaliza data de compilação e duração e descarta atualizações transitórias de progresso com retorno de carro. O teste funcional de progresso com uma thread compara a sequência e os percentuais, normalizando a estimativa de tempo.
5. Calcular medianas, intervalos interquartis e mediana de `100 × (B/A − 1)` sobre os pares. A mediana das variações absolutas de A/A estima o ruído por métrica e cenário. Confirmar uma direção somente se ela superar esse ruído e aparecer em pelo menos 7/8 dos pares **em cada série**. O mesmo critério exige 19/21 no índice e 21/24 no diagnóstico ampliado da extração. Os 5% são um limiar de investigação. A contagem de pares é uma regra descritiva de decisão, sem inferência de significância estatística.

### Cargas

| Operação | Dados e controles |
|---|---|
| Criação e extração | 16 MiB de binário pseudoaleatório e 16 MiB de texto repetido. Métodos `00` e `10`, blocos de até 1 MiB, fragmentação 4, uma e três threads. A extração usa arquivos produzidos por A. |
| Atualização | 160 arquivos de 128 KiB com duplicação. Alteração de 16 arquivos, uma adição e uma exclusão. A vazão usa os 2,125 MiB escritos nos arquivos novos ou alterados. A repetição sem mudanças preserva os bytes do histórico. |
| Listagem | 4.000 arquivos em três versões, com mil alterações em cada atualização. Última versão e histórico com `-all 2`. |
| Índice isolado | [Programa de medição](../../../tests/benchmarks/index.cpp) que inclui a implementação privada de cada versão, sem adicionar símbolos à API. Entradas com 1, 64 ou 1.024 referências. Inserção em mapa vazio e substituição em mapa já preenchido. Preparação e validação campo a campo fora do tempo de `readIndex`. |

O programa do índice mede somente o tempo da rotina. O RSS e a CPU do processo completo incluiriam a construção dos dados e a validação. A contagem de chamadas ao `operator new` escalar e de bytes solicitados usa outro binário, sem contaminar a medição de tempo. Ela não inclui operações diretas de `malloc`, realocações em C ou o custo do alocador.

### Resultados das duas séries completas

A candidata reduziu o tempo de extração com o método `00` nas duas quantidades de threads. No índice, o ganho mais consistente foi a inserção de novas entradas. Das 42 comparações de tempo, CPU e memória, 20 mostraram redução de custo, 22 ficaram inconclusivas e nenhuma confirmou aumento. Nenhuma mediana pareada de custo aumentou mais de 5% em qualquer das duas séries finais.

A tabela apresenta o tempo em milissegundos. Cada seta liga as medianas individuais de A e B. As porcentagens são calculadas **por par** antes de obter a mediana, de modo que podem diferir da razão entre os tempos exibidos. Os identificadores correspondem aos arquivos de amostras. O sufixo `t1` ou `t3` indica o número de threads.

| Cenário | A → B, série 1 (ms) | Variação 1 | A → B, série 2 (ms) | Variação 2 | Ruído A/A | Tempo |
|---|---:|---:|---:|---:|---:|---|
| `create-00-t1` | 109,67 → 108,16 | −2,70% | 125,74 → 125,11 | +0,47% | 5,14% | Inconclusivo |
| `extract-00-t1` | 97,57 → 85,93 | −10,94% | 97,48 → 86,90 | −10,98% | 6,10% | Redução |
| `create-00-t3` | 130,91 → 127,66 | −4,68% | 123,01 → 116,59 | −3,40% | 0,83% | Inconclusivo |
| `extract-00-t3` | 48,24 → 43,80 | −9,96% | 48,08 → 44,92 | −8,94% | 1,26% | Redução |
| `create-10-t1` | 117,49 → 114,75 | −2,23% | 124,40 → 122,25 | −2,29% | 0,89% | Redução |
| `extract-10-t1` | 203,90 → 201,22 | −0,44% | 192,48 → 189,75 | −1,97% | 1,88% | Inconclusivo |
| `create-10-t3` | 117,96 → 114,32 | −4,80% | 152,68 → 149,05 | −3,10% | 1,33% | Inconclusivo |
| `extract-10-t3` | 95,22 → 92,10 | −2,98% | 93,83 → 91,91 | −1,56% | 2,94% | Inconclusivo |
| `update` | 13,98 → 13,66 | −1,39% | 12,31 → 12,06 | −2,10% | 1,59% | Inconclusivo |
| `unchanged` | 5,33 → 5,30 | −0,32% | 5,13 → 5,13 | +1,49% | 2,21% | Inconclusivo |
| `list-latest` | 17,21 → 16,85 | −0,17% | 16,47 → 16,39 | −0,92% | 2,10% | Inconclusivo |
| `list-all` | 19,13 → 18,88 | −2,94% | 17,55 → 17,22 | −1,95% | 2,44% | Inconclusivo |
| `insert-50000x1` | 4,75 → 3,86 | −19,74% | 4,92 → 4,25 | −14,57% | 3,14% | Redução |
| `replace-50000x1` | 4,03 → 3,84 | −5,17% | 3,89 → 3,69 | −3,79% | 3,96% | Inconclusivo |
| `insert-50000x64` | 5,33 → 4,37 | −17,76% | 5,06 → 4,32 | −15,25% | 2,76% | Redução |
| `replace-50000x64` | 4,69 → 4,38 | −9,39% | 4,28 → 3,92 | −8,67% | 2,71% | Redução |
| `insert-5000x1024` | 1,23 → 0,97 | −20,68% | 1,16 → 0,94 | −19,42% | 1,53% | Redução |
| `replace-5000x1024` | 1,07 → 0,98 | −8,35% | 1,10 → 0,99 | −9,33% | 1,77% | Redução |

- **Extração.** No método `00`, B terminou antes em 8/8 pares com uma thread e em 7/8 com três threads em cada série. A vazão de uma thread passou de 327,97 para 372,39 MiB/s e de 328,28 para 368,23 MiB/s. A de três threads passou de 663,42 para 730,52 MiB/s e de 665,61 para 712,31 MiB/s. A CPU caiu entre 10,10% e 12,16%. No método `10`, houve queda de CPU com três threads, mas o tempo de parede permaneceu inconclusivo nas séries completas.
- **Criação.** O tempo do método `10` com uma thread caiu 2,23% e 2,29%. As duas quantidades de threads produziram arquivos idênticos de 25.532.579 bytes com `00` e de 16.822.294 bytes com `10`.
- **Atualização e listagem.** O histórico atualizado tinha 19.078.987 bytes e permaneceu idêntico ao repetir a adição sem mudanças. O histórico usado para listar tinha 595.314 bytes. A redução de tempo da listagem observada em uma etapa intermediária não atingiu o critério de confirmação na versão final. O pico de RSS caiu 0,77% e 1,02% na listagem corrente e 1,42% nas duas séries de histórico completo.
- **Índice.** As três inserções foram mais rápidas em todos os 21 pares de cada série. A substituição de entradas com 64 ou 1.024 referências também mostrou redução. O caso de uma referência ficou inconclusivo. Esses tempos cobrem a aplicação dos registros ao mapa em memória.

| Inserção | Chamadas a `operator new`, A → B | Bytes solicitados, A → B |
|---|---:|---:|
| 50.000 entradas × 1 referência | 150.000 → 100.000 | 6.000.000 → 5.800.000 |
| 50.000 entradas × 64 referências | 150.000 → 100.000 | 31.200.000 → 18.400.000 |
| 5.000 entradas × 1.024 referências | 15.000 → 10.000 | 41.520.000 → 21.040.000 |

A inserção evitou uma alocação por entrada, reduzindo em um terço o número de chamadas observadas. Na substituição de registros de mesma largura, as chamadas e os bytes solicitados foram iguais entre A e B. A versão anterior podia reutilizar a capacidade do vetor de destino. A transferência de propriedade evita copiar cada referência.

### Investigação da extração

Na versão intermediária, a extração `10` com uma thread chegou a variar +5,36% em uma série e +0,53% na repetição. Em duas séries adicionais de 24 pares, as medianas foram +0,30% e +0,28%, sob ruído de 1,91%. A CPU de `00` com três threads variou +3,71% e +3,69% nesses ensaios. Essa recorrência motivou testes isolados antes da decisão final.

- Aumentar o buffer inicial para 64 KiB elevou o pico de memória com três threads e foi descartado. Reaproveitar a chamadora em arquivos indexados evitou o custo de um leitor e de uma thread adicional.
- Executar todos os trabalhadores em segundo plano, alinhar objetos locais e remover uma cópia curta de checksum não resolveram a variação. A troca cruzada das bibliotecas entre os executáveis tampouco isolou a causa. Essas combinações ficaram fora do produto.
- Converter os estados internos do pós-processador em uma enumeração e reorganizar o teste de estado a cada byte aumentou o tempo de `10` no piloto. Essa tentativa foi descartada. Os novos contratos de estados e erros permaneceram.
- A implementação escolhida resolve o caminho de saída uma vez por chamada de descompressão após carregar o cabeçalho. O programa PCOMP continua sob responsabilidade de `PostProcessor::write`. A saída direta mantém o mesmo destino, a verificação de checksum, o limite parcial e a descarga no fim do segmento. O ganho observado com `00` no piloto reapareceu nas séries completas.

### Confirmação com 24 pares de extração

O ensaio adicional usou os mesmos executáveis e dados da comparação principal. Cada cenário teve um novo controle e duas séries de 24 pares. Os tempos estão em milissegundos.

| Cenário | A → B, série 1 (ms) | Variação 1 | A → B, série 2 (ms) | Variação 2 | Ruído A/A | Tempo |
|---|---:|---:|---:|---:|---:|---|
| `extract-00-t1` | 96,86 → 86,58 | −10,54% | 133,61 → 110,19 | −12,07% | 2,38% | Redução |
| `extract-00-t3` | 47,45 → 42,80 | −8,88% | 87,42 → 77,15 | −7,21% | 6,04% | Redução |
| `extract-10-t1` | 211,26 → 208,13 | −4,39% | 221,95 → 215,40 | −2,43% | 2,83% | Inconclusivo |
| `extract-10-t3` | 99,02 → 97,77 | −1,30% | 113,39 → 113,03 | −0,62% | 3,11% | Inconclusivo |

No par 23 de `extract-00-t1` da segunda série, A levou 517,2 ms de tempo de parede e 211,2 ms de CPU. As medianas de ambas as variantes também subiram nessa série. A causa da oscilação não foi determinada. Todas as amostras foram conservadas e os quatro cenários repetidos integralmente em uma terceira série.

A [comparação da primeira com a terceira série](extract/confirmation.csv) manteve a classificação dos quatro tempos. Na terceira, a redução em `00` foi de 9,89% com uma thread (95,52 → 85,55 ms, 24/24 pares) e 8,51% com três (47,08 → 43,08 ms, 22/24). Os resultados de tempo em `10` permaneceram inconclusivos. Os números principais acima incluem todas as observações das séries originais.

### Evidências

Os arquivos contêm **2.100 medições em 1.050 pares**, incluindo os controles A/A, e **140 amostras de aquecimento** separadas. Os aquecimentos internos do leitor de índice e as execuções exclusivas de contagem de alocações ficam fora desses totais. O SHA-256 dos fontes de produção de B foi `67306b791719d067d9e4fc31194e3feacf16c91e140381da05971e665c0ccb1d`. A identificação inclui o Makefile, `libzpaq.h`, `src` e `third_party`. O resumo das diferenças de produção e os hashes dos executáveis constam nos metadados.

| Série | Entradas, ambiente e alocações | Medições brutas | Estatísticas |
|---|---|---|---|
| Controle completo | [Metadados](control/metadata.json) | [JSONL](control/samples.jsonl) | [CSV](control/summary.csv) |
| Completa 1 | [Metadados](round-1/metadata.json) | [JSONL](round-1/samples.jsonl) | [CSV](round-1/summary.csv) |
| Completa 2 | [Metadados](round-2/metadata.json) | [JSONL](round-2/samples.jsonl) | [CSV](round-2/summary.csv) |
| Controle de extração | [Metadados](extract/control/metadata.json) | [JSONL](extract/control/samples.jsonl) | [CSV](extract/control/summary.csv) |
| Extração 1 | [Metadados](extract/round-1/metadata.json) | [JSONL](extract/round-1/samples.jsonl) | [CSV](extract/round-1/summary.csv) |
| Extração 2 | [Metadados](extract/round-2/metadata.json) | [JSONL](extract/round-2/samples.jsonl) | [CSV](extract/round-2/summary.csv) |
| Extração 3 | [Metadados](extract/round-3/metadata.json) | [JSONL](extract/round-3/samples.jsonl) | [CSV](extract/round-3/summary.csv) |

Os arquivos de comparação em CSV reúnem as [42 métricas das séries completas](comparison.csv), as [12 da extração ampliada](extract/comparison.csv) e a [repetição adicional](extract/confirmation.csv).

## Reprodução local

A partir da raiz do projeto, com os dois objetos Git disponíveis, os comandos abaixo recompilam e testam o código. A referência é extraída do Git sem trocar a revisão da árvore de trabalho.

```sh
make clean
make -j4
make check
make coverage
make coverage-reference
make check-sanitize
make check-tsan
```

A matriz adicional usa binários otimizados e fica separada da suíte principal para que o custo das compressões maiores não se multiplique em todas as compilações instrumentadas. Depois de `make check`, executar na raiz.

```sh
PYTHONPATH=tests ZPAQ_TEST_BINARY="$PWD/zpaq" ZPAQ_CAPTURE=0 python3 -m unittest -v compatibility.large_archives
```

Os comandos de desempenho devem rodar em sequência no macOS. O [executor](../../../tests/benchmarks/compare.py) monta cópias independentes e grava cada série em `build/bench/AAAAMMDD-HHMMSS`. Uma execução de triagem com `--mode quick` usa três pares por cenário. Os modos completos são os usados para decidir.

```sh
make benchmark BENCH_ARGS="--mode control"
make benchmark
make benchmark
```

Para repetir somente a investigação de extração com 24 pares, usar os comandos a seguir.

```sh
make benchmark BENCH_ARGS="--part extract --mode control"
make benchmark BENCH_ARGS="--part extract"
make benchmark BENCH_ARGS="--part extract"
# Repetição adicional para verificar a oscilação da segunda série
make benchmark BENCH_ARGS="--part extract"
```

O [comparador](../../../tests/benchmarks/assess.py) recebe os diretórios na ordem controle, primeira série e segunda série. Rejeita amostras incompletas, pares fora de ordem, execuções com falha, resultados divergentes e diferenças de binário ou ambiente entre as séries comparadas. Para conferir os dados anexos sem recompilar o ZPAQ, executar na raiz do repositório.

```sh
D=docs/testing/cpp14
python3 tests/benchmarks/assess.py "$D/control" "$D/round-1" "$D/round-2" | diff - "$D/comparison.csv"
D=docs/testing/cpp14/extract
python3 tests/benchmarks/assess.py "$D/control" "$D/round-1" "$D/round-2" | diff - "$D/comparison.csv"
python3 tests/benchmarks/assess.py "$D/control" "$D/round-1" "$D/round-3" | diff - "$D/confirmation.csv"
```

Para gerar novamente o resumo individual de uma série local, passar o diretório a `python3 tests/benchmarks/results.py`. Isso reescreve apenas o `summary.csv` daquele diretório. Cada resumo traz as medianas e os intervalos interquartis por variante, tempo de parede e CPU em ms, RSS em MiB, vazão em MiB/s quando há volume de entrada definido e tamanho do arquivo em bytes. A vazão é o volume lógico dividido pela mediana do tempo. As colunas `B_lower` e `B_higher` contam pares em que B teve custo menor e maior, respectivamente. Empates ficam fora de ambas as contagens.

## Limites

A validação de execução é local ao macOS ARM64 com `-DNOJIT`. Windows, Linux e JIT x86 permanecem sem teste de execução. O arquivo de JIT também passou por verificação sintática sem `NOJIT` neste compilador. Os testes de cabeçalho e a comparação de símbolos cobrem este ambiente e estes consumidores. O ThreadSanitizer depende dos escalonamentos exercitados. A carga da máquina e o cache do sistema não são isolados, portanto pequenas variações exigem cautela. Os dados são sintéticos e o cronômetro do índice não representa o tempo de uma operação completa.
