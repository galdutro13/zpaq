# Metaprogramação em C++23 no ZPAQ

A comparação parte de `53b77318d37db748c9df0b4f08b537d1dcd0338b`. As duas variantes usam C++23. A versão 7.15 em `9ab539f` continua sendo a referência para a CLI, o formato e o consumidor com o cabeçalho histórico.

Mantivemos cinco das seis propostas. A especialização de LZ77 reduziu o tempo de compressão por hash em cargas estruturadas e binárias. O executável cresceu 112 bytes. A tentativa de acelerar PCOMP foi descartada após regressões de desempenho. Os testes de comportamento e compatibilidade passaram.

## Decisões

| Área | Mudança | Evidência |
|---|---|---|
| [Preditor](../../../src/libzpaq/predictor.cpp#L10) e [empacotamento](../../../src/archive/packing.cpp#L158) | Três tabelas locais `constexpr` expressam as fórmulas com aritmética inteira. A cópia para o preditor continua sob demanda. | Todos os 1.536 valores coincidiram. Antes das alterações na escrita do índice, os objetos de `predictor.cpp` e `packing.cpp` eram idênticos aos originais. |
| [Leitura de palavras](../../../src/common/byte_order.h#L13) | O conceito interno `WireWord` admite os inteiros sem sinal de 16, 32 e 64 bits usados no formato. O [leitor do índice](../../../src/archive/reader.cpp#L16) usa a ordem little-endian. | Rejeição de `bool`, de inteiros com sinal e de um único byte. Leituras desalinhadas nas duas ordens. |
| [Escrita do índice](../../../src/archive/journal.h#L8) | `puti<N>` exige uma largura de 1 a 8 bytes e mantém a escrita byte a byte. | Verificação de todas as larguras, descarte dos bits altos, sentinela negativa e falha parcial. Depois de dois bytes aceitos, o erro continua sendo `StringBuffer overflow`. |
| [`Array<T>`](../../../libzpaq.h#L774) | A documentação explicita o armazenamento zerado e o alinhamento de 64 bytes. As verificações de tipo ficam no consumidor de teste. | Cobertura de ponteiros, agregados simples, tipos incompletos usados por referência e realocação. Os traços de tipo por si só não garantem que todos os bits em zero representem um valor válido. |
| [Modelos embutidos](../../../src/libzpaq/compressor.cpp#L28) | `validModelLengths` verifica durante a compilação os três comprimentos, o terminador de cada registro e a sentinela final. | Uma versão com registros separados acrescentou duas relocações no objeto. A versão compacta preservou o objeto original byte a byte. O consumidor confere os três cabeçalhos completos e os erros de nível. |
| [LZ77](../../../src/libzpaq/transforms.cpp#L191) | `fill` seleciona uma das duas instâncias de `fillLz` por buffer. O parâmetro booleano distingue a busca por tabela hash da busca por vetor de sufixos. | A especialização reduziu o tempo de compressão de dados pseudoaleatórios em relação à variável local. O código de máquina de `transforms.o` cresceu 244 bytes. |

### Equivalência das tabelas

Comparei os inicializadores gerados em C++ com os literais extraídos de `53b7731`, incluindo as 96 posições que o compilador preenchia com zero em `discount`. O primeiro elemento de `sdt2k` vale zero. Em `sdt`, a divisão inteira precede a multiplicação. Os resumos SHA-256 usam 32 bits em ordem little-endian nas duas primeiras linhas e um byte por elemento na terceira.

| Tabela | Elementos | SHA-256 |
|---|---:|---|
| `sdt2k` | 256 | `99a50e6e0fa2a81a598a5feff8bd7d4ca5d63787522b76814193a17a3e20e41e` |
| `sdt` | 1.024 | `ddd6fbfa2ed71c2f6a0f36cce0b7a8c6fd0c06771b935a8e840ca4f39f429d52` |
| `discount` | 256 | `0e46b766b50f63368cc7a11149643aa71f4767f04ef134939a61c80a3e8bea31` |

### Alternativas avaliadas

Os relatórios em [trials](trials) registram as comparações intermediárias. Antes da especialização de LZ77 e sem a alteração de PCOMP, a [CLI](trials/all-quality.csv) já extraía os arquivos do método `10` em menos tempo. As [operações isoladas](trials/operations-quality.csv) não apresentaram variação confirmada nessa etapa. Isso limita a atribuição dos ganhos de extração a uma mudança específica.

Na primeira experiência com LZ77, uma variável booleana local eliminou a segunda leitura do ponteiro `isa`, mas as decisões dentro do laço permaneceram no código ARM64. Em [duas séries de 21 pares](trials/spec-inv.csv), a especialização reduziu o tempo em relação a essa alternativa em 4,34% e 4,63% no nível 1 e 4,60% e 4,98% no nível 2 para a busca por hash em dados pseudoaleatórios. A busca por vetor de sufixos no nível 1 reduziu o tempo em 2,20% e 1,84% nesses mesmos dados. Nenhuma carga isolada mostrou aumento confirmado. A [comparação adicional da CLI](trials/spec-cli.csv) com a etapa anterior à alteração de LZ77 usou 24 pares por cenário em cada série. A extração `10` com uma thread caiu 4,52% e 4,68%. As demais variações de tempo foram inconclusivas.

A variante de [PCOMP](../../../src/libzpaq/codec.cpp#L233) chamava o programa carregado diretamente no laço de descompressão. A saída da instrução `OUT` e a descarga depois do marcador de fim permaneceram corretas. O [tempo da decodificação isolada](trials/operations-pcomp.csv) caiu 1,69% e 1,63% com LZ77 e 14,72% e 18,56% com um programa mínimo. Na [CLI](trials/all-pcomp.csv), a compressão de registros estruturados ficou 3,20% e 1,58% mais lenta. Houve também aumentos confirmados em duas cargas com vetor de sufixos. Na [comparação direta com a etapa anterior](trials/pc-extract.csv), em 24 pares por série, a extração com método `10` levou 12,96% e 14,87% a mais com uma thread e 9,95% e 9,67% a mais com três. A alteração foi descartada. O teste que confere o processamento de segmentos vazios e não vazios, a soma de verificação e o byte final foi mantido.

O projeto já seleciona os modos do interpretador ZPAQL na compilação. Preservamos os callbacks virtuais de entrada e saída, as tabelas com arredondamento em ponto flutuante e as rotinas de criptografia. Expandir rodadas dependentes com parâmetros variádicos e expressões de dobra aumentaria a dificuldade de revisão, sem benefício demonstrado. Gerar em tempo de compilação uma segunda cópia das tabelas de AES acrescentaria cerca de 5 KiB de constantes e ainda exigiria a inicialização dos membros de cada instância para manter a disposição dos dados.

## Protocolo de comparação

Os dois lados usam o Apple Clang 21.0.0, a mesma libc++, Apple M5, macOS 27.3 ARM64 e `-std=c++23 -O3 -march=native -Dunix -DNOJIT -pthread`. O Mac usou a bateria durante todas as séries. O roteiro registra a fonte de energia, a carga da máquina, os hashes dos arquivos de código e dos executáveis e a identidade dos casos. Usa semente 715, datas fixas, `LC_ALL=C` e `TZ=UTC`. Nenhuma compilação ou suíte de testes do projeto corre em paralelo com os benchmarks. A temperatura, o escalonamento entre os núcleos e a carga alheia ao processo podem variar.

O grupo `all` mantém os 13 cenários da CLI e os 12 de leitura do índice da [migração anterior](../cpp23/README.md). O grupo [`operations`](../../../tests/benchmarks/operations.cpp) acrescenta 19 cenários. Mede a escrita de 40.000 registros com 64 referências e atributos alternados, a criação de seis blocos com os três modelos embutidos, quatro formas de descompressão e 13 cargas de compressão. Os ensaios de transformação usam 512 KiB de dados por execução. As entradas incluem texto repetido, registros com campos variáveis e bytes pseudoaleatórios.

A CLI inclui o custo do processo e registra tempo decorrido, CPU e pico de memória. As operações de biblioteca usam o relógio monotônico dentro do executável. A geração do conteúdo e a verificação da restauração ficam fora do intervalo. Os testes comparam tamanho e SHA-256 da saída binária. Nos casos de transformação, conferem também cada byte restaurado. O contador de alocações do índice roda em outro executável.

Cada grupo tem um controle com duas execuções da referência por par e duas séries independentes de comparação. Um par inicial aquece cada cenário. Os demais alternam a ordem de execução. O sinal da diferença é o de `100 × (candidata / referência − 1)`. Para confirmar uma direção, **ambas** as medianas pareadas precisam exceder em módulo a mediana das diferenças absolutas do controle, com concordância de pelo menos 7 de 8 pares da CLI ou 19 de 21 pares isolados em cada série. O critério é empírico. Valores inconclusivos não demonstram equivalência de desempenho.

A decisão é por cenário. Uma otimização precisa demonstrar ganho representativo sem perda confirmada nas demais cargas. Para melhorias de manutenção ou segurança, o limite de 3% sobre a maior mediana de tempo só se aplica quando existe um benefício concreto. CPU, memória, custo de compilação e tamanho dos arquivos são avaliados separadamente.

## Resultados de desempenho

Dos 44 cenários, **6 levaram menos tempo, 38 foram inconclusivos e nenhum teve aumento confirmado**. A campanha final reuniu 2.265 pares medidos, incluindo os controles, e descartou 132 pares de aquecimento. Os relatórios de [CLI e índice](all.csv) e [operações isoladas](operations.csv) incluem a variação do controle, os tempos medianos e o número de pares em cada direção.

Cada célula traz a primeira e a segunda série, nessa ordem. Os tempos estão em milissegundos. A variação é a mediana dos percentuais de cada par.

| Cenário | Referência | Candidata | Variação do tempo |
|---|---:|---:|---:|
| `extract-10-t1` | 147,518 / 139,872 | 124,108 / 122,472 | -14,77% / -13,35% |
| `extract-10-t3` | 72,468 / 72,535 | 62,551 / 60,238 | -13,05% / -16,96% |
| `decode-lz` | 22,641 / 22,086 | 21,960 / 21,536 | -2,73% / -2,31% |
| `encode-1-hash-records` | 3,791 / 3,869 | 3,678 / 3,678 | -3,11% / -4,48% |
| `encode-1-hash-random` | 14,547 / 14,661 | 13,964 / 14,017 | -4,35% / -4,25% |
| `encode-2-hash-random` | 15,028 / 13,481 | 14,353 / 12,857 | -4,89% / -4,37% |

A busca por hash em registros no nível 2 teve medianas favoráveis, mas só 17 dos 21 pares na primeira série foram mais rápidos. O mínimo era 19. A escrita do índice, as leituras do índice, os modelos embutidos e a criação de arquivos pela CLI também ficaram inconclusivos.

Em um [ensaio adicional com o próprio ZPAQ](trials/corpus/README.md), a compressão por hash de nível 1 levou 2,71% e 2,94% menos tempo para o código-fonte e 4,06% e 4,30% menos para o executável. No nível 2, o tempo de compressão do executável caiu 5,25% e 5,10% em relação à referência e 3,76% e 4,15% em relação à alternativa com variável local. Esse ganho em uma entrada real justificou manter as duas instâncias da função. As buscas por vetor de sufixos ficaram inconclusivas nesse ensaio.

As comparações anteriores da [CLI](trials/all-spec.csv) e das [operações](trials/operations-spec.csv) sobre os mesmos executáveis confirmaram a direção nos mesmos seis cenários. A especialização atua na compressão. Os objetos `codec.o` e `zpaql.o` coincidiram byte a byte com a referência. A posição das funções no executável mudou. Os tempos de extração e de decodificação descrevem os binários medidos e não permitem atribuir o ganho ao algoritmo de compressão.

Na CLI, o **tempo de CPU** caiu em três casos. Com o método `10`, caiu 14,92% e 13,12% com uma thread e 14,32% e 16,52% com três. Com o método `00` e uma thread, caiu 2,83% e 2,64% na extração. O pico de memória ficou inconclusivo nos 13 cenários. As 12 leituras de índice mantiveram a contagem de alocações e a quantidade de bytes solicitados. Os tamanhos, os resumos do conteúdo e as mensagens normalizadas coincidiram em todas as comparações aplicáveis.

### Dados da campanha

Cada diretório contém `metadata.json`, `samples.jsonl` e `summary.csv`. O primeiro arquivo identifica o ambiente, os programas e as entradas. O segundo preserva a ordem das execuções, inclusive o aquecimento. O terceiro resume as medianas e os intervalos interquartis.

| Grupo | Controle | Série 1 | Série 2 |
|---|---|---|---|
| CLI e leitura do índice | [356 pares](all-control/) | [356 pares](all-1/) | [356 pares](all-2/) |
| Operações isoladas | [399 pares](operations-control/) | [399 pares](operations-1/) | [399 pares](operations-2/) |

Os relatórios foram recalculados a partir das amostras. A conferência incluiu os hashes dos programas, dos arquivos de código e dos roteiros. Em cópias temporárias, a análise rejeitou 12 alterações deliberadas nos metadados e nas amostras, incluindo trocas de compilação, de fonte de energia, de entradas e de resultados, ausência e inversão de registros e duração nula.

O ensaio com o próprio ZPAQ tem [amostras, variantes e comandos próprios](trials/corpus/README.md#conferência-dos-resultados). Para os demais ensaios intermediários, este diretório guarda os CSVs comparativos. Os arquivos temporários e as amostras desses ensaios ficaram em `build/meta-53b7731/`, fora do controle de versão.

## Compilação e tamanho

O [roteiro de medição](../../../tests/benchmarks/costs.py) fez um par de aquecimento e seis pares alternados em cada etapa. O [controle](build-costs-control.json) usa a referência dos dois lados. A [primeira série](build-costs-1.json) e a [segunda série](build-costs-2.json) comparam a referência e a candidata. A compilação limpa usa `make -j4`. A incremental força a reconstrução das oito unidades de tradução alteradas e confere a lista no log do compilador. A terceira medida compila o mesmo consumidor público nos dois diretórios, sem ligação. A primeira coleta exploratória mostrou variação até no consumidor com cabeçalho idêntico. A medição abaixo acrescentou o controle com a mesma fonte e a seleção explícita das unidades.

Tempos em milissegundos, com a mediana seguida do mínimo e do máximo. A variação representa a mediana das diferenças percentuais por par, que pode ter sinal diferente da razão das duas medianas de tempo. A última coluna mostra a mediana absoluta no controle.

| Operação | Série | Referência | Candidata | Variação | Controle |
|---|---:|---:|---:|---:|---:|
| Compilação limpa | 1 | 4281,5 (3660,0–4840,7) | 3834,7 (3647,4–4818,0) | -5,48% | 3,54% |
| Compilação limpa | 2 | 3502,6 (3355,1–4900,0) | 3649,5 (3319,9–3803,7) | -1,39% | 3,54% |
| Recompilação de oito unidades | 1 | 1056,9 (960,3–1454,0) | 1093,6 (990,0–1369,8) | -1,24% | 3,44% |
| Recompilação de oito unidades | 2 | 975,7 (922,7–1131,1) | 942,0 (896,3–1090,7) | -2,22% | 3,44% |
| Consumidor público | 1 | 808,2 (737,3–950,8) | 781,2 (731,0–850,8) | -4,44% | 7,04% |
| Consumidor público | 2 | 730,0 (710,4–754,5) | 744,0 (705,9–809,4) | +2,03% | 7,04% |

O segundo ensaio de compilação limpa ficou dentro da variação do controle. A recompilação incremental ficou dentro dessa variação nas duas séries. Para o consumidor, o sentido da diferença se inverteu. Os dados não sustentam uma mudança consistente de custo de compilação.

| Produto | Referência em bytes | Candidata em bytes | Diferença em bytes |
|---|---:|---:|---:|
| Executável | 425.432 | 425.544 | +112 (0,026%) |
| Seção de instruções do executável | 290.688 | 290.764 | +76 (0,026%) |
| Biblioteca estática | 313.600 | 314.168 | +568 (0,181%) |
| Objeto do consumidor | 186.176 | 186.176 | 0 |

O aumento de 244 bytes nas instruções de `transforms.o` foi parcialmente compensado pela redução de 168 bytes no conjunto de `add.o`, `packing.o` e `repack.o`. As instruções das demais unidades alteradas mantiveram o tamanho.

## Validação funcional

| Verificação | Resultado no macOS ARM64 com `NOJIT` |
|---|---|
| Compilação limpa e `make check` | 6 casos de caracterização, 13 de regressão, 5 de contrato da CLI e 5 de compatibilidade. Passaram as duas compilações do [consumidor público](../../../tests/contract/library.cpp) e o [contrato interno](../../../tests/contract/archive.cpp). |
| Reprodução em cópia isolada | Uma cópia local de `53b7731` com as alterações e os arquivos novos reproduziu todos os objetos de produção e o executável byte a byte. A suíte principal e a conferência das amostras passaram novamente. |
| `make coverage-reference` | O teste original, o consumidor com o cabeçalho histórico e os 29 testes Python passaram em 7.15. [Cobertura da referência](coverage-reference.json) |
| [Matriz multibloco](../../../tests/compatibility/large_archives.py) | 24 arquivos e 48 leituras cruzadas. Igualdade binária em `00`, `10`, `20`, `30`, `40`, `50` e `s0` com 1, 2 ou 4 threads. No caso criptografado, o salt varia e a comparação usa o conteúdo restaurado e os metadados. |
| Contratos públicos | A saída do pré-processador para `libzpaq.h` coincidiu com a de `53b7731`. Os 112 símbolos externos fortes e os tamanhos e alinhamentos de 19 tipos coincidiram. As duas instâncias internas de `fillLz` são símbolos fracos ocultos neste ambiente. |
| Instrumentação | ASan e UBSan na mesma execução e TSan em outra. Nenhum diagnóstico nas suítes executadas. Compilação adicional com `-Wall -Wextra -Werror` dos fontes e contratos atuais. |
| Transformações | O consumidor confere 32 blocos com quatro métodos, incluindo entradas vazias e limites de 4.096 e 16.384 bytes. Um ensaio privado comparou 420 saídas de LZ77, E8E9 e BWT com a referência. Incluiu o vetor de sufixos fornecido pelo chamador nos casos aplicáveis. |
| Modelos e PCOMP | Os testes comparam os cabeçalhos e as mensagens para níveis inválidos. Uma verificação de compilação separada rejeitou comprimentos inválidos, dados truncados e terminadores incorretos. O programa de pós-processamento recebeu o marcador final antes da descarga, inclusive no segmento vazio. |

[Sumário de cobertura](coverage.json) com pisos de 80% de linhas e 65% de ramos por área própria. A dependência de terceiros é medida separadamente.

| Área | Linhas | Ramos | Funções |
|---|---:|---:|---:|
| CLI, plataforma e arquivamento | 2.284/2.423 (94,26%) | 1.373/1.684 (81,53%) | 131/132 (99,24%) |
| libzpaq | 3.011/3.248 (92,70%) | 1.699/2.034 (83,53%) | 218/219 (99,54%) |
| Cabeçalhos comuns | 35/35 (100%) | 11/12 (91,67%) | 9/9 (100%) |

Os resultados se limitam ao Mac testado. Os caminhos de Windows, Linux e JIT x86 não tiveram validação de execução nesta etapa.

## Reprodução

Execute na raiz de uma cópia que contenha os objetos Git de `53b7731` e `9ab539f`. A campanha histórica também precisa de `855cd22`. Use o mesmo compilador, feche outros trabalhos intensivos, mantenha a fonte de energia e execute os comandos em série. O diretório temporário recebe uma nova campanha sem alterar as evidências deste relatório.

```sh
export LC_ALL=C TZ=UTC
make clean
make -j4 CXX=clang++
make CXX=clang++ check
PYTHONPATH=tests ZPAQ_TEST_BINARY="$PWD/zpaq" ZPAQ_CAPTURE=0 \
  python3 -m unittest -v compatibility.large_archives
make coverage
make check-sanitize
make check-tsan
make coverage-reference

out=$(mktemp -d)
python3 tests/benchmarks/costs.py --control > "$out/build-costs-control.json"
python3 tests/benchmarks/costs.py > "$out/build-costs-1.json"
python3 tests/benchmarks/costs.py > "$out/build-costs-2.json"
for run in all-control operations-control all-1 operations-1 operations-2 all-2
do
  mode=full
  test "${run#*-}" != control || mode=control
  python3 tests/benchmarks/compare.py --comparison meta --part "${run%-*}" \
    --mode "$mode" --output "$out/$run"
done
for part in all operations
do
  python3 tests/benchmarks/assess.py "$out/$part-control" "$out/$part-1" \
    "$out/$part-2" > "$out/$part.csv"
done
```

Para conferir os relatórios arquivados sem executar os binários, use o comando abaixo. A comparação falha se o CSV calculado a partir das amostras for diferente do arquivo registrado.

```sh
dir=docs/testing/metaprogramming
for part in all operations
do
  python3 tests/benchmarks/assess.py "$dir/$part-control" "$dir/$part-1" \
    "$dir/$part-2" | cmp - "$dir/$part.csv"
done
python3 tests/benchmarks/campaign.py --verify docs/testing/cpp23
python3 tests/benchmarks/campaign.py --verify docs/testing/cpp23/initial
```
