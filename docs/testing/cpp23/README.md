# Migração do ZPAQ 7.15 para C++23

A CLI, a biblioteca, os testes e os consumidores de `libzpaq.h` passam a exigir **C++23**. Na comparação com a versão modular C++14, a candidata reduziu o tempo em **16 de 25 cenários**. Nos outros nove, o resultado foi inconclusivo. Nenhum cenário da candidata apresentou aumento confirmado de tempo ou CPU. O pico de memória residente aumentou em sete dos 13 cenários da CLI, com variações pareadas confirmadas de até **0,99%** na campanha principal.

[Resultados da migração](total.csv) · [Troca do padrão](standard.csv) · [Mudanças de código](code.csv) · [Cobertura](coverage.json) · [Como reproduzir](#reprodução-local)

Os 29 testes Python, os três executáveis de contrato e as 48 leituras cruzadas adicionais passaram em 18 de dezembro de 2026. Os [metadados](total-1/metadata.json) identificam o código-fonte e os executáveis por SHA-256. A impressão digital dos arquivos de produção da candidata é `12057a33ce61003ec1dd3ccf3e100ce5d66048cbaa15ef52cb395aa6b2b2e80a`.

## Como migrar consumidores

Recompile a biblioteca e **todos os consumidores** com `-std=c++23` e uma biblioteca padrão que ofereça os recursos usados pelo projeto, inclusive `std::expected` e `std::byteswap`. Use `make clean` antes de mudar o padrão. Quem já implementa `Reader`, `Writer` e `libzpaq::error` pode manter essas implementações. Os métodos existentes de `StringBuffer` continuam disponíveis.

```cpp
libzpaq::StringBuffer data;
data.write("a\0b", 3);
const auto bytes = data.view();  // std::span<const char>, tamanho 3
```

A visão inclui todos os bytes escritos, inclusive os já lidos, e preserva o cursor. É preciso obtê-la de um objeto que continue vivo, renová-la após alterações e evitar armazená-la fora desse período. A assinatura impede seu uso direto em temporários. Se `resize()` ultrapassou a alocação, pedir a visão chama `libzpaq::error`. O [consumidor independente](../../../tests/contract/library.cpp) exercita esse contrato.

## Decisões de implementação

O código usa recursos de C++17 para conversão decimal, atualização do mapa e seleção do modo de execução do interpretador em tempo de compilação. C++20 fornece as visões de bytes, os algoritmos de intervalos e as operações de bits. C++23 fornece `std::expected` para os erros de leitura e `std::byteswap` para a conversão da ordem de bytes.

| Área | Mudança e contrato preservado |
|---|---|
| Índice | `std::span` delimita cada bloco. `std::string_view` procura o terminador do nome em até 65.536 bytes. O mapa passa a possuir a chave. `std::expected` leva erros de metadados até o callback existente. Até os registros descartados pelos filtros têm seus tamanhos validados. |
| Histórico | `insert_or_assign` substitui a entrada inteira, inclusive nas exclusões. O leitor usa a posição vizinha para chaves crescentes ou decrescentes e volta à busca normal quando a ordem muda. O mapa aceita nomes repetidos e fora de ordem e mantém os iteradores usados pelos blocos. |
| Seleção | `starts_with`, `ends_with` e os algoritmos de `std::ranges` explicitam as comparações e a precedência de inclusão e exclusão. A correspondência de caminhos preserva as regras de separador e curinga. |
| Números | Uma rotina com `std::to_chars` atende aos dois usos de `itos`. Mantém a largura mínima, zeros à esquerda e o resultado vazio de `itos(0, 0)`. O diagnóstico de `-mx0,0c6000` continua mostrando o token histórico `/`. |
| Compressão | `std::bit_width`, `std::popcount` e `std::has_single_bit` substituem cálculos manuais. O LZ77 usa a largura diretamente na avaliação de correspondências. Os contratos cobrem zero, potências de dois e extremos inteiros. |
| Interpretador | `if constexpr` distingue a execução normal até `HALT` da execução de uma instrução por chamada usada no rastreamento externo. Uma única implementação das instruções atende aos dois modos. |
| Palavras binárias | `std::endian`, `std::byteswap` e cópias com `memcpy` tratam a ordem de bytes e o desalinhamento. O índice de deduplicação mantém a ordem nativa. `std::rotl` e `std::rotr` expressam as rotações dos algoritmos existentes. |
| Entrada e saída | A leitura conserva os bytes pendentes ao mudar de fragmento. Na extração, o tamanho de cada fragmento é conferido antes do checksum. A escrita copia trechos até o limite do buffer de 64 KiB. Um buffer exatamente cheio permanece pendente até nova escrita, descarga, reposicionamento ou fechamento explícito. |

### Alternativas examinadas

Transferir o cálculo do SHA-1 para uma segunda passagem pelo fragmento ampliou o trabalho de leitura sem trazer ganho no piloto. A versão final mantém a atualização incremental. Mantivemos a fila, o semáforo cancelável e o grupo de threads. A substituição direta por `std::counting_semaphore` ou `std::jthread` exigiria implementar novamente o despertar de todas as esperas e o encerramento ordenado. O uso de `std::flat_map` também exigiria rever os iteradores que os blocos retêm durante a operação.

A [arquitetura](../../architecture/README.md) descreve os módulos. A [matriz de comportamentos](../../behavior/README.md) relaciona os riscos aos testes. A referência da CLI, do formato e do cabeçalho histórico é `9ab539f644e364f0d92e2918b90ce2534c75653f`. As referências esperadas e o código de terceiros permanecem intactos.

## Validação funcional e cobertura

A compilação de referência de `855cd22` passou na suíte então disponível, com 26 casos Python, tanto em C++14 quanto com o código de produção recompilado em C++23. A suíte ampliada preservou os testes e os arquivos esperados.

| Verificação | Resultado |
|---|---|
| `make clean`, `make -j6` e `make check` | 6 casos de caracterização, 13 de regressão, 5 de contrato da CLI e 5 de compatibilidade. Passaram os dois consumidores da biblioteca e o contrato interno. |
| Contratos novos | Visões binárias e limites do buffer, nomes de até 65.535 bytes, índices incompletos e reordenados, substituição e exclusão, acessos desalinhados, formatação decimal, limites da fragmentação e rastreamento de ZPAQL. |
| `make coverage-reference` | O teste original, a suíte Python e o consumidor com o cabeçalho histórico passaram em 7.15. [Cobertura de 7.15](coverage-7.15.json) |
| `make check-sanitize` e `make check-tsan` | ASan e UBSan juntos e TSan em uma compilação separada. Nenhum diagnóstico dos sanitizadores nos cenários executados. |
| [Matriz adicional multibloco](../../../tests/compatibility/large_archives.py) | 24 arquivos produzidos e 48 leituras cruzadas com 7.15. Mesmos bytes com uma, duas e quatro threads em `00`, `10`, `20`, `30`, `40`, `50` e `s0`. A versão criptografada foi validada por conteúdo e metadados, respeitando o salt aleatório. |
| Consumidores | C++11, 14, 17 e 20 recebem o diagnóstico de versão mínima. O consumidor compilado em C++23 com o cabeçalho de 7.15 executa com a nova biblioteca. O conjunto de 112 símbolos externos fortes coincide com o da referência modular. |

O teste de instalação usou `DESTDIR` temporário e confirmou os arquivos e modos 0755 e 0644 do executável e do manual. Um programa externo compilou e executou com apenas o cabeçalho e a biblioteca estática atuais. As medidas de `sizeof` e `alignof` coincidiram para 17 tipos examinados nas três variantes, entre eles `ZPAQL`, `StringBuffer`, `Compressor` e `Decompresser`.

Com TSan, também repetimos o contrato interno 20 vezes e os dois testes de concorrência cinco vezes. Todos passaram, incluindo a saída por exceção do produtor e o cancelamento de esperas.

O código atual e seus testes passaram com `-Wall -Wextra -Werror`. Com essas opções adicionais, a compilação do consumidor com o cabeçalho original de 7.15 falha por dois avisos preexistentes. O parâmetro `size` está sem uso na linha 1275 e há uma subtração de ponteiro nulo na linha 926. O teste normal de compatibilidade passa. O cabeçalho histórico foi preservado sem supressões.

Os [resultados de cobertura](coverage.json) usam os mesmos pisos de 80% das linhas e 65% dos ramos em cada área própria. Os cabeçalhos comuns são contabilizados uma única vez. A dependência de terceiros é medida separadamente.

| Área | Linhas | Ramos | Funções |
|---|---:|---:|---:|
| CLI, plataforma e arquivamento | 2284/2425 (94,19%) | 1371/1684 (81,41%) | 124/125 (99,20%) |
| Biblioteca e cabeçalho público | 2995/3243 (92,35%) | 1686/2036 (82,81%) | 207/208 (99,52%) |
| Cabeçalhos comuns | 35/35 (100,00%) | 11/12 (91,67%) | 7/7 (100,00%) |
| divsufsort (terceiros) | 787/1207 (65,20%) | 526/1036 (50,77%) | 30/37 (81,08%) |

A cobertura de linhas e ramos da [versão C++14](../cpp14/coverage.json) era de 93,69% e 80,05% na aplicação e 92,41% e 82,71% na biblioteca. A divisão por área mudou com a criação dos dois cabeçalhos comuns. As funções próprias sem chamadas continuam sendo `OutputFile::put` e `LZBuffer::get`. A suíte exercita esses caminhos por operações em bloco.

## Como ler as medições

A campanha usa o mesmo Mac com Apple M5, 10 núcleos e 32 GiB de RAM, macOS 27.3 ARM64, Apple Clang 21.0.0, libc++ `220106` e Python 3.13.13. As opções comuns foram `-O3 -march=native -Dunix -DNOJIT -pthread`. As variantes foram recompiladas em diretórios temporários separados, antes de cronometrar cada série. Os testes funcionais e os sanitizadores rodaram em separado.

| Variante | Fontes | Compilação | Comparação |
|---|---|---|---|
| A | `855cd22c45735d4ce3144ad4dc1237791a074282` | C++14 | Referência do projeto modular |
| B | Mesmo conteúdo de A | C++23 | A/B isola a mudança do padrão |
| C | Árvore local migrada | C++23 | B/C isola a implementação. A/C mede a migração completa |

A execução usou semente 715, datas fixas, `LC_ALL=C`, `TZ=UTC` e a mesma fonte de energia. O roteiro registra a carga do sistema e confere a alimentação no início, no fim e após cada cenário. Uma mudança de alimentação invalidou ensaios preliminares. Toda a campanha aqui analisada usou bateria. A carga de fundo, a temperatura e a distribuição das threads pelos núcleos podem variar.

Os arquivos `metadata.json` guardam os comandos, as impressões digitais dos fontes, binários, entradas e scripts, além da contagem de alocações. Em `samples.jsonl` e `summary.csv`, as letras A e B significam o lado esquerdo e o direito da comparação. Consulte `variant` nos metadados para identificar cada executável. Os diretórios `total-control` e `code-control` são, respectivamente, A/A e B/B.

### Cargas da CLI

Cada execução inclui o processo inteiro. Fora do intervalo medido, o roteiro recompõe as entradas e confere códigos de saída, mensagens normalizadas, bytes e tamanhos dos arquivos, conteúdo extraído, nomes, modos e datas. As listagens preservam a ordem. O progresso assíncrono é removido apenas para a comparação das mensagens no benchmark. A suíte funcional o testa separadamente.

- Criação e extração de 32 MiB com 16 MiB de dados pseudoaleatórios e 16 MiB de texto repetido, métodos `00` e `10`, uma e três threads.
- Atualização de 160 arquivos de 128 KiB com duplicatas, 16 substituições, uma exclusão e uma inclusão, seguida de uma tentativa sem mudanças.
- Listagem atual e histórica de 4.000 arquivos em três versões. Compressão de 115.000 registros estruturados com `10` e uma thread.

### Leitura isolada do índice

O cronômetro interno mede uma chamada a `readIndex`, após três passagens de preparação. A construção do bloco e a verificação de cada nome, atributo, referência e contador ficam fora do intervalo. As cargas ordenadas incluem 50.000 registros com 1 ou 64 referências e 5.000 com 1.024 referências. Para uma referência, também há dois grupos de nomes com prefixos trocados, ordem decrescente e embaralhamento determinístico. Cada combinação exercita inserção e substituição. A instrumentação de `operator new` escalar está em um executável separado. A medição exclui chamadas diretas de `malloc` e outras formas de alocação.

### Decisão por cenário

Após descartar um par de aquecimento por cenário, cada série alterna a ordem dos executáveis em oito pares da CLI ou 21 pares do índice. Cada célula mostra as duas medianas de `100 × (direita / esquerda − 1)`, em porcentagem. Uma queda indica menor custo. A direção é confirmada apenas quando **ambas** as medianas superam em módulo a mediana das diferenças absolutas do controle e ao menos 7 de 8 ou 19 de 21 pares concordam em **cada** série. O critério é empírico. Não representa um intervalo de confiança.

A tolerância de 3% aplica-se à maior das duas medianas de tempo em uma piora confirmada e exige um benefício claro de qualidade ou segurança. Uma otimização de desempenho é descartada se causar perda confirmada em carga representativa. CPU e memória são avaliadas separadamente. Uma média entre cenários não decide o aceite.

## Desempenho por cenário

A campanha principal registrou **2.848 pares medidos**, dos quais 832 na CLI e 2.016 no índice, além de 200 pares de aquecimento descartados. As oito séries coincidiram nos comandos, nas entradas e nos resultados funcionais normalizados. O efeito total A/C foi medido diretamente.

- **A/B** — Recompilar os mesmos fontes com C++23 aumentou o tempo em `create-10-t3` em 2,32% e 4,12%. O ruído do controle foi 1,56%. Essa configuração intermediária excedeu o limite de 3%. No mesmo cenário, as alterações de implementação reduziram o tempo em 5,63% e 6,77% frente a B, e o resultado final frente a A foi 5,41% e 3,59% menor.
- **B/C** — Houve ganhos de tempo em 19 cenários e resultados inconclusivos em seis. A extração `10` com uma thread passou de piora na primeira candidata a reduções de 19,68% e 20,33%. Com três threads, foram 18,04% e 17,93%.
- **A/C** — Os quatro casos de criação, a extração `10` com uma thread e o texto estruturado tiveram ganhos confirmados. As duas listagens, a atualização, a operação sem mudanças e três cenários de extração ficaram inconclusivos nessa campanha. Os dez cenários de índice com nomes ordenados ou prefixos trocados melhoraram. O embaralhamento ficou inconclusivo tanto na inserção quanto na substituição. Nenhum resultado final exigiu usar a tolerância para perdas de tempo.

Os percentuais são as medianas pareadas da primeira e da segunda série. **↓** indica custo menor confirmado, **↑** custo maior confirmado e **·** resultado inconclusivo. Os CSVs incluem valores absolutos, ruído e contagem por direção. Os resumos de cada série incluem amplitude interquartil, vazão quando aplicável e tamanho do arquivo.

### Tempo decorrido

| Cenário | Padrão A/B | Código B/C | Migração A/C |
|---|---:|---:|---:|
| `create-00-t1` | +1,37 / +0,83 · | -17,74 / -16,79 ↓ | -16,23 / -15,16 ↓ |
| `extract-00-t1` | -0,58 / +0,07 · | -1,59 / -0,35 · | -0,21 / -0,22 · |
| `create-00-t3` | +2,74 / +3,48 · | -11,47 / -5,90 ↓ | -5,16 / -4,50 ↓ |
| `extract-00-t3` | -0,74 / +1,12 · | -0,76 / +0,50 · | -1,18 / -0,34 · |
| `create-10-t1` | +1,91 / +0,60 · | -17,55 / -16,43 ↓ | -14,22 / -13,94 ↓ |
| `extract-10-t1` | 0,00 / -2,48 · | -19,68 / -20,33 ↓ | -17,86 / -21,43 ↓ |
| `create-10-t3` | +2,32 / +4,12 ↑ | -5,63 / -6,77 ↓ | -5,41 / -3,59 ↓ |
| `extract-10-t3` | -7,37 / -7,90 · | -18,04 / -17,93 ↓ | -20,98 / -19,97 · |
| `update` | +0,26 / +2,04 · | -5,32 / -4,41 ↓ | -3,28 / -4,21 · |
| `unchanged` | +3,60 / -0,99 · | -0,11 / +0,01 · | +0,94 / -0,90 · |
| `list-latest` | -0,70 / +0,57 · | -0,52 / -1,34 · | -2,32 / -3,17 · |
| `list-all` | -0,31 / -0,02 · | -2,15 / -2,33 ↓ | -3,52 / -2,05 · |
| `structured-10-t1` | -2,20 / -2,49 · | -9,68 / -9,54 ↓ | -9,86 / -8,15 ↓ |
| `insert-50000x1` | +0,64 / -0,16 · | -25,32 / -24,25 ↓ | -26,57 / -25,06 ↓ |
| `replace-50000x1` | +0,89 / -0,37 · | -58,63 / -57,56 ↓ | -58,68 / -57,74 ↓ |
| `insert-50000x64` | +2,50 / +0,82 · | -24,67 / -24,45 ↓ | -24,84 / -24,31 ↓ |
| `replace-50000x64` | -0,95 / +0,86 · | -53,21 / -53,24 ↓ | -54,65 / -54,30 ↓ |
| `insert-5000x1024` | +1,13 / -0,82 · | -9,29 / -7,97 ↓ | -5,28 / -5,95 ↓ |
| `replace-5000x1024` | +3,67 / +0,65 · | -20,44 / -18,27 ↓ | -15,88 / -18,34 ↓ |
| `insert-50000x1-renamed` | -3,05 / -0,60 · | -10,22 / -12,42 ↓ | -10,67 / -13,49 ↓ |
| `replace-50000x1-renamed` | -1,12 / +0,38 · | -29,41 / -29,25 ↓ | -27,65 / -26,45 ↓ |
| `insert-50000x1-reverse` | +0,80 / -0,61 · | -55,96 / -55,84 ↓ | -55,63 / -54,51 ↓ |
| `replace-50000x1-reverse` | +0,35 / +0,86 · | -59,16 / -59,34 ↓ | -57,92 / -59,02 ↓ |
| `insert-50000x1-shuffled` | +0,44 / -0,79 · | -0,78 / -0,94 · | -0,85 / -2,30 · |
| `replace-50000x1-shuffled` | -2,10 / +0,80 · | +1,76 / +0,56 · | -0,14 / +2,81 · |

### Confirmação independente da extração

Na matriz principal, `extract-10-t3` melhorou em 6 de 8 pares da primeira série e 8 de 8 da segunda. O resultado principal permanece inconclusivo. Para investigar essa variação, repetimos os **quatro** cenários de extração com um novo controle A/A e duas séries A/C de 24 pares por cenário. Foram mais 288 pares medidos nas mesmas condições, com as mesmas entradas, binários e saídas. O critério proporcional exige 21 de 24 pares em cada série e medianas acima do ruído.

| Método e threads | Ruído A/A | Variações de tempo A/C | Pares mais rápidos | Resultado adicional |
|---|---:|---:|---:|---|
| `00`, uma | 0,73% | −0,37% / +0,12% | 16 e 11 | Inconclusivo |
| `00`, três | 2,36% | −0,16% / +0,12% | 13 e 10 | Inconclusivo |
| `10`, uma | 2,71% | −20,53% / −21,48% | 23 e 24 | Menor tempo |
| `10`, três | 2,43% | −19,25% / −18,67% | 24 e 24 | Menor tempo |

A [comparação adicional](extract/total.csv) também confirmou redução de CPU com `10` e aumento de 0,73% no RSS desse método com uma thread. Para reproduzir, execute `make benchmark BENCH_ARGS="--comparison total --mode control --part extract"` e depois duas vezes o mesmo comando com `--mode full`. Passe os três diretórios, na ordem das execuções, a `tests/benchmarks/assess.py`.

### CPU, memória e alocações

A soma dos tempos de usuário e sistema caiu de forma confirmada em sete cenários A/C. Em `update`, a CPU caiu 13,81% e 14,90%, enquanto o tempo decorrido permaneceu inconclusivo. A medição da CLI usa os dados do processo via `wait4`, com RSS em bytes no Darwin. Entre os sete aumentos confirmados de RSS, as diferenças entre as medianas absolutas variaram de 16 a 88 KiB nas séries principais. Esse custo acompanha a migração e foi registrado mesmo nos cenários em que o tempo caiu.

As chamadas a `operator new` escalar e os bytes solicitados no índice coincidiram em A, B e C para cada carga. Os valores abaixo são por leitura. A contagem para uma referência se manteve nas quatro ordens de nomes.

| Registros × referências | Inserção, chamadas | Inserção, bytes | Substituição, chamadas | Substituição, bytes |
|---|---:|---:|---:|---:|
| 50.000 × 1 | 100.000 | 5.800.000 | 50.000 | 200.000 |
| 50.000 × 64 | 100.000 | 18.400.000 | 50.000 | 12.800.000 |
| 5.000 × 1.024 | 10.000 | 21.040.000 | 5.000 | 20.480.000 |

A seção `__TEXT` medida com `size` ocupou 272 KiB em A e 336 KiB tanto em B quanto em C. Os executáveis tinham 357.160, 423.560 e 425.432 bytes, respectivamente. A maior parte do aumento do arquivo executável já aparece ao trocar o padrão. Os dados de alocação do índice não explicam diferenças de páginas residentes na CLI. Essas observações não isolam a causa de cada variação de RSS.

<details>
<summary>Variação percentual do tempo de CPU da CLI, somando usuário e sistema</summary>

| Cenário | Padrão A/B | Código B/C | Migração A/C |
|---|---:|---:|---:|
| `create-00-t1` | +1,57 / +1,21 · | -18,81 / -17,22 ↓ | -17,82 / -15,73 ↓ |
| `extract-00-t1` | -0,15 / +0,33 · | -1,88 / -0,29 · | -0,34 / -0,27 · |
| `create-00-t3` | +1,40 / +0,78 · | -22,96 / -18,11 ↓ | -17,38 / -17,48 ↓ |
| `extract-00-t3` | -0,89 / +0,63 · | -1,52 / -0,35 · | -1,52 / -0,89 · |
| `create-10-t1` | +2,11 / +1,67 · | -16,01 / -14,57 ↓ | -12,40 / -12,10 ↓ |
| `extract-10-t1` | -1,13 / -2,46 · | -20,11 / -20,51 ↓ | -17,82 / -21,57 ↓ |
| `create-10-t3` | +1,74 / +3,10 · | -12,69 / -13,48 ↓ | -14,42 / -12,18 ↓ |
| `extract-10-t3` | -6,18 / -6,57 · | -19,21 / -19,48 ↓ | -21,11 / -21,93 · |
| `update` | +2,18 / +0,94 · | -16,00 / -14,35 ↓ | -13,81 / -14,90 ↓ |
| `unchanged` | +1,20 / -0,15 · | -0,33 / +1,50 · | -0,17 / -0,54 · |
| `list-latest` | -0,40 / -0,26 · | -0,66 / -2,54 · | -2,53 / -2,79 · |
| `list-all` | -0,23 / -0,38 · | -2,52 / -2,44 ↓ | -3,07 / -2,69 · |
| `structured-10-t1` | -1,23 / -2,54 · | -9,41 / -9,04 ↓ | -9,17 / -7,16 ↓ |

</details>

<details>
<summary>Variação percentual do pico de memória residente da CLI</summary>

| Cenário | Padrão A/B | Código B/C | Migração A/C |
|---|---:|---:|---:|
| `create-00-t1` | +0,33 / +0,33 ↑ | +0,41 / +0,49 ↑ | +0,58 / +0,58 ↑ |
| `extract-00-t1` | 0,00 / -0,25 · | +0,74 / +0,49 ↑ | +0,99 / +0,99 ↑ |
| `create-00-t3` | +0,22 / +0,17 · | +0,13 / +0,13 · | +0,26 / +0,35 · |
| `extract-00-t3` | -0,35 / +0,35 · | +0,23 / +0,12 · | +0,12 / +0,47 · |
| `create-10-t1` | +0,89 / +0,73 · | -0,32 / -0,32 · | +0,65 / +0,73 ↑ |
| `extract-10-t1` | -0,37 / -0,37 · | +0,92 / +1,10 ↑ | +0,73 / +0,92 ↑ |
| `create-10-t3` | +0,46 / +0,51 ↑ | -0,04 / -0,08 · | +0,51 / +0,46 ↑ |
| `extract-10-t3` | +1,15 / -2,07 · | +0,79 / +1,33 · | +5,08 / 0,00 · |
| `update` | +0,36 / +0,27 · | +0,36 / +0,36 ↑ | +0,54 / +0,54 · |
| `unchanged` | 0,00 / 0,00 · | +0,61 / +0,30 · | +1,86 / +0,92 · |
| `list-latest` | 0,00 / 0,00 · | +0,52 / +0,52 ↑ | +0,77 / +0,52 ↑ |
| `list-all` | -0,48 / -0,48 · | +0,48 / +0,72 ↑ | 0,00 / +0,48 · |
| `structured-10-t1` | +0,90 / +0,36 · | -0,09 / 0,00 · | +0,81 / +0,90 ↑ |

</details>

## O que mudou depois dos primeiros ensaios

Na primeira campanha completa, a comparação B/C confirmou uma piora de **2,247% e 3,052%** em `extract-10-t1`. A segunda mediana ultrapassou o limite de 3%. Na comparação A/B dessa campanha, a simples troca do padrão também elevou o tempo de `create-00-t3` em **1,610% e 3,836%**. Esses valores pertencem às [medições iniciais](initial/), com seis cenários de índice.

O diagnóstico separou os dados pseudoaleatórios do texto repetido. O custo de extração apareceu principalmente no texto, que exerce o pós-processamento interpretado. Mantendo os mesmos códigos de operação, especializamos o laço de execução de ZPAQL em tempo de compilação. A execução normal evita retornar ao chamador entre instruções e preserva a interface de passo único. A redução no piloto isolado motivou nova campanha completa. O ensaio identifica o caminho sensível ao custo, sem atribuí-lo a uma instrução específica do compilador.

A primeira estratégia para inserir registros no mapa supunha a próxima chave em posição crescente. Um piloto com nomes em ordem inversa e embaralhados mostrou custo adicional em ambas as ordens. O leitor agora acompanha a direção da sequência e desativa a sugestão de posição quando a direção muda. Para avaliar essa decisão de forma reproduzível, a campanha final acrescenta seis cenários. As medições da primeira candidata não entram no cálculo dos resultados finais.

## Reprodução local

Usar um checkout com os objetos Git de `9ab539f` e `855cd22`. Os [pré-requisitos e alvos de teste](../README.md) incluem Python, Make e as ferramentas LLVM. Em macOS, a sequência abaixo executa as verificações funcionais e depois as medições, sem sobreposição.

```sh
make clean
make -j6
make check
PYTHONPATH=tests ZPAQ_TEST_BINARY="$PWD/zpaq" ZPAQ_CAPTURE=0 \
  python3 -m unittest -v compatibility.large_archives
make coverage
make coverage-reference
make check-sanitize
make check-tsan
make benchmark-matrix
```

[O roteiro da campanha](../../../tests/benchmarks/campaign.py) cria um diretório novo em `build/bench/campaign-<UTC>`. Executa A/A e B/B, seguidos por A/B, A/C, B/C, B/C, A/C e A/B. Compara os ambientes, os arquivos de entrada, as respostas e os binários entre séries e grava os três relatórios. Use `make benchmark BENCH_ARGS="--comparison code --mode full --part index"` para medir apenas o índice entre B e C. O modo `quick` serve para exploração.

Para conferir os resultados arquivados sem executar o ZPAQ nem alterar os dados, use o primeiro comando. O segundo mostra como recalcular somente a comparação A/C.

```sh
python3 tests/benchmarks/campaign.py --verify docs/testing/cpp23
python3 tests/benchmarks/assess.py docs/testing/cpp23/total-control \
  docs/testing/cpp23/total-1 docs/testing/cpp23/total-2
```

Em uma cópia temporária, o verificador rejeitou 22 alterações simuladas nos registros, incluindo a troca do padrão, da versão de libc++, de entradas, do binário, da alimentação elétrica, de mensagens e da ordem dos pares. A conferência dos relatórios a partir dos dados brutos incluiu as 19 séries da primeira candidata, da campanha principal e da confirmação adicional.

Os [resultados de C++14](../cpp14/README.md) pertencem a uma campanha anterior, com outra referência. O leitor continua aceitando seus metadados. As comparações de desempenho deste relatório usam exclusivamente medições pareadas da campanha de C++23.

## Alcance da validação

A execução cobre macOS ARM64 com `-DNOJIT`. Windows, Linux e o JIT x86 permanecem sem validação de execução neste ciclo. Os resultados de desempenho são específicos do equipamento, do compilador, das entradas e da configuração. As verificações de concorrência cobrem as intercalações observadas. A compatibilidade com o cabeçalho histórico foi exercitada neste ambiente e não constitui garantia de ABI entre compiladores.
