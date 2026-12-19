# Desempenho e consumo de recursos do ZPAQ

Esta campanha mede o efeito das otimizações sobre a revisão `53a9dab` em C++23. A versão 7.15 em `9ab539f` serve de referência de compatibilidade. Avaliamos 34 alterações de produção em dez áreas e mantivemos 23. As onze alternativas descartadas estão separadas do código distribuído. Os resultados se aplicam ao Mac ARM64 com o JIT desabilitado e às entradas descritas no [protocolo](method.md).

**O tempo caiu em 11 dos 13 cenários históricos da CLI e o consumo de CPU caiu em todos os 13.** A extração sem modelagem com uma thread levou 77,3% a 77,4% menos tempo. Na criação com três threads e o mesmo método, o pico de memória caiu 47,0%. Em uma atualização incremental, o tempo caiu 15,3% a 15,6% e o pico de memória, 18,2% a 18,4%.

Nos 44 cenários históricos, incluindo as operações isoladas, houve 15 reduções de tempo confirmadas, 29 resultados inconclusivos e nenhum aumento confirmado. Uma média global dependeria do peso dado a cada operação.

Incluindo os ensaios direcionados, 126 de 144 cargas da CLI tiveram redução confirmada de tempo e 18 ficaram inconclusivas. O consumo de CPU diminuiu em 132 casos, sem aumentos confirmados. O pico de memória caiu em 87 e subiu em um caso. As demais diferenças ficaram abaixo dos critérios de confirmação. Ao todo, medimos 194 cenários distintos. A matriz ampliada repete 16 medições históricas, apresentadas em suas respectivas séries.

**Duas ressalvas para a leitura dos totais.** A [repetição da restauração](review/repeat-transforms.csv) voltou a sugerir uma possível perda de tempo com BWT e não confirmou o ganho de tempo com LZ77. Os resultados das duas transformações merecem cautela. O [aumento de memória](final/idle.csv) em streaming com uma thread foi de 16 KiB. O executável cresceu 4,32% e a biblioteca estática, 1,64%.

## Tempo e recursos nas mesmas operações

Cada célula mostra as medianas das diferenças percentuais pareadas na primeira e na segunda série. Valores negativos indicam menor custo. O tempo de CPU soma processamento em modo usuário e sistema de todas as threads. O pico de memória residente inclui o processo inteiro.

| Carga da CLI | Tempo decorrido | Tempo de CPU | Pico de memória |
|---|---:|---:|---:|
| Criar, método `00`, 3 threads | −25,3% / −24,2% | −46,5% / −46,0% | −47,0% / −47,0% |
| Restaurar, método `00`, 1 thread | −77,4% / −77,3% | −78,8% / −78,7% | −1,2% / −1,5% |
| Atualizar um backup | −15,3% / −15,6% | −36,4% / −36,5% | −18,4% / −18,2% |
| Listar os 10 maiores entre 100 mil | −9,6% / −9,7% | −9,8% / −9,7% | inconclusivo |
| Restaurar 256 KiB com senha, 8 threads | −52,7% / −53,2% | −89,4% / −89,5% | −86,0% / −86,0% |
| Restaurar 32 MiB sem senha, 8 threads | −62,0% / −63,2% | −80,9% / −81,1% | −25,3% / −22,3% |
| Restaurar 32 MiB com senha, 8 threads | −63,5% / −63,6% | −86,3% / −86,1% | −80,6% / −80,4% |
| Restaurar fragmentos compartilhados, 8 threads | −45,7% / −44,9% | −47,8% / −47,9% | −9,2% / −8,3% |
| Criar com 64 MiB, método `00`, 8 threads | −24,4% / −28,5% | −48,2% / −50,9% | −73,6% / −73,8% |
| Criar com 64 MiB, método `14`, 8 threads | −34,1% / −32,5% | −49,5% / −47,7% | −58,7% / −58,7% |
| Adicionar sem conteúdo novo, 8 threads | −9,3% / −7,6% | −38,4% / −29,4% | −14,9% / −14,1% |

## Comparação acumulada

A é a versão em `53a9dab`. B é o resultado das alterações mantidas. Medimos 144 casos de CLI e 66 de operações isoladas, incluindo as repetições dos controles históricos nas matrizes ampliadas. Excluídos os aquecimentos, são 5.076 pares A/B e 2.538 pares A/A. Os travessões indicam métricas que não se aplicam ao cronômetro interno de uma operação. Cada link abre o CSV completo.

| Confronto | Casos | Menor tempo | Inconclusivos | Maior tempo | Menor CPU | Maior CPU | Menor pico | Maior pico |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| [CLI e índices históricos](final/all.csv) | 25 | 13 | 12 | 0 | 13 | 0 | 7 | 0 |
| [Operações históricas](final/operations.csv) | 19 | 2 | 17 | 0 | — | — | — | — |
| [Resumo, diretórios e filtros](final/list.csv) | 18 | 13 | 5 | 0 | 14 | 0 | 5 | 0 |
| [Histórico e partes](final/parts.csv) | 6 | 5 | 1 | 0 | 5 | 0 | 3 | 0 |
| [Leitores, chaves e atualizações](final/read.csv) | 26 | 26 | 0 | 0 | 26 | 0 | 23 | 0 |
| [Fragmentos e restauração](final/output.csv) | 36 | 36 | 0 | 0 | 36 | 0 | 29 | 0 |
| [Codec e transformações](final/codec.csv) | 6 | 5 | 1 | 0 | 5 | 0 | 2 | 0 |
| [Atualizações e filas pequenas](final/idle.csv) | 24 | 17 | 7 | 0 | 19 | 0 | 9 | 1 |
| [Compactação de 64 MiB](final/queue.csv) | 15 | 13 | 2 | 0 | 14 | 0 | 9 | 0 |
| [Índice ampliado](final/index-op.csv) | 18 | 5 | 13 | 0 | — | — | — | — |
| [SHA-1 e AES-CTR](final/crypto-op.csv) | 3 | 3 | 0 | 0 | — | — | — | — |
| [Comparação de nomes](final/filters-op.csv) | 3 | 3 | 0 | 0 | — | — | — | — |
| [Busca em partes](final/parts-op.csv) | 3 | 2 | 1 | 0 | — | — | — | — |
| [Codificação e decodificação](final/codec-op.csv) | 8 | 4 | 4 | 0 | — | — | — | — |

### Tempo de execução na CLI histórica, em ms

As setas ligam as medianas de tempo da base e da candidata. Cada percentual é a mediana das variações por par. A coluna de resultado exige concordância entre as duas séries e compara a variação com a do controle. O [protocolo](method.md) descreve as regras e a geração dos dados.

| Cenário | Série 1, A → B | Série 2, A → B | Variação 1 | Variação 2 | Resultado |
|---|---:|---:|---:|---:|---|
| `create-00-t1` | 139,11 → 98,27 | 133,74 → 98,73 | -28,6% | -25,1% | redução |
| `extract-00-t1` | 108,74 → 24,41 | 106,71 → 24,27 | -77,4% | -77,3% | redução |
| `create-00-t3` | 141,02 → 101,09 | 132,53 → 99,04 | -25,3% | -24,2% | redução |
| `extract-00-t3` | 51,11 → 14,90 | 49,87 → 15,17 | -70,4% | -69,6% | redução |
| `create-10-t1` | 148,27 → 115,30 | 147,70 → 114,58 | -22,1% | -22,8% | redução |
| `extract-10-t1` | 183,80 → 136,47 | 184,29 → 134,54 | -25,5% | -27,3% | redução |
| `create-10-t3` | 136,06 → 102,85 | 136,43 → 100,11 | -24,9% | -26,2% | redução |
| `extract-10-t3` | 89,03 → 70,63 | 87,88 → 68,72 | -21,8% | -20,2% | redução |
| `update` | 15,05 → 12,84 | 16,53 → 14,09 | -15,3% | -15,6% | redução |
| `unchanged` | 5,90 → 5,48 | 5,84 → 5,64 | -6,4% | -2,5% | inconclusivo |
| `list-latest` | 21,26 → 20,23 | 21,47 → 20,16 | -4,8% | -6,2% | inconclusivo |
| `list-all` | 22,56 → 21,15 | 25,66 → 23,73 | -6,2% | -7,4% | redução |
| `structured-10-t1` | 78,87 → 69,53 | 79,11 → 69,35 | -12,1% | -12,6% | redução |

### Tempo de execução em cargas específicas, em ms

| Cenário | Série 1, A → B | Série 2, A → B | Variação 1 | Variação 2 | Resultado |
|---|---:|---:|---:|---:|---|
| `top-10-of-100000` | 284,33 → 254,28 | 341,02 → 311,55 | -9,6% | -9,7% | redução |
| `top-12500-of-100000` | 278,15 → 256,25 | 308,02 → 284,08 | -7,4% | -6,2% | redução |
| `top-12501-of-100000` | 321,71 → 309,99 | 349,39 → 335,05 | -3,6% | -5,5% | inconclusivo |
| `top-50000-of-100000` | 492,32 → 472,05 | 323,45 → 309,45 | -4,7% | -4,2% | inconclusivo |
| `nested-summary` | 55,38 → 47,98 | 49,12 → 43,81 | -11,8% | -10,9% | redução |
| `history-100` | 12,13 → 9,45 | 12,15 → 9,38 | -21,7% | -21,2% | redução |
| `readers-00-encrypted-t8` | 68,31 → 32,42 | 66,73 → 30,73 | -52,7% | -53,2% | redução |
| `keys-00-encrypted-t8` | 85,27 → 37,52 | 83,23 → 36,04 | -54,7% | -56,7% | redução |
| `crypto-00-encrypted-t1` | 413,50 → 84,22 | 343,64 → 72,65 | -79,6% | -78,9% | redução |
| `append-encrypted-t1` | 295,70 → 140,22 | 300,88 → 143,49 | -52,3% | -52,2% | redução |
| `write-ordered-12000` | 33,40 → 27,34 | 27,65 → 22,93 | -18,7% | -16,8% | redução |
| `write-shuffled-12000` | 96,37 → 29,51 | 83,69 → 25,99 | -69,5% | -69,0% | redução |
| `shared-write-t8` | 94,66 → 51,83 | 77,83 → 43,17 | -45,7% | -44,9% | redução |
| `add-codec-s0` | 279,13 → 77,63 | 242,27 → 62,92 | -73,9% | -73,9% | redução |
| `extract-codec-s0` | 500,66 → 256,17 | 524,51 → 274,67 | -49,4% | -49,4% | redução |
| `add-blob-14-t8` | 340,55 → 217,18 | 368,73 → 238,39 | -34,1% | -32,5% | redução |
| `add-repeated-10-t8` | 297,18 → 229,72 | 230,98 → 182,26 | -24,0% | -22,2% | redução |

### Pico de memória residente, em MiB

| Cenário | Série 1, A → B | Série 2, A → B | Variação 1 | Variação 2 | Resultado |
|---|---:|---:|---:|---:|---|
| `top-10-of-100000` | 18,31 → 18,31 | 18,31 → 18,31 | 0,0% | 0,0% | inconclusivo |
| `readers-00-encrypted-t8` | 130,88 → 18,28 | 130,90 → 18,28 | -86,0% | -86,0% | redução |
| `keys-00-plain-t8` | 14,59 → 10,94 | 14,41 → 10,92 | -25,1% | -24,3% | redução |
| `keys-00-encrypted-t8` | 141,54 → 27,04 | 141,05 → 27,03 | -80,9% | -80,8% | redução |
| `crypto-00-plain-t8` | 15,40 → 11,53 | 14,69 → 11,42 | -25,3% | -22,3% | redução |
| `crypto-00-encrypted-t8` | 142,31 → 27,60 | 141,76 → 27,70 | -80,6% | -80,4% | redução |
| `unchanged-t8` | 2,46 → 2,09 | 2,44 → 2,09 | -14,9% | -14,1% | redução |
| `add-blob-00-t8` | 37,82 → 10,02 | 37,65 → 9,85 | -73,6% | -73,8% | redução |
| `add-blob-10-t8` | 37,88 → 10,05 | 37,71 → 9,91 | -73,5% | -73,7% | redução |
| `add-blob-14-t8` | 137,12 → 56,67 | 137,34 → 56,72 | -58,7% | -58,7% | redução |
| `add-repeated-10-t8` | 6,40 → 6,42 | 6,39 → 6,41 | 0,5% | 0,2% | inconclusivo |

### Operações isoladas selecionadas, em ms

O tempo aqui corresponde ao trecho medido dentro do processo. Os custos de abertura, seleção e gravação podem mudar o resultado na CLI. Para LZ77 e inserções com listas longas, os ensaios abaixo repetem o controle histórico na matriz ampliada. Os [ajustes após as comparações acumuladas](#ajustes-após-as-comparações-acumuladas) explicam o motivo.

| Cenário | Série 1, A → B | Série 2, A → B | Variação 1 | Variação 2 | Resultado |
|---|---:|---:|---:|---:|---|
| `insert-5000x1024` | 1,15 → 0,92 | 1,19 → 1,01 | -19,5% | -14,8% | redução |
| `replace-5000x1024` | 1,01 → 0,84 | 1,02 → 0,85 | -15,7% | -17,3% | redução |
| `insert-50000x1-filtered` | 3,50 → 1,70 | 3,98 → 2,21 | -51,6% | -44,1% | redução |
| `stars` | 1,81 → 0,07 | 1,79 → 0,07 | -96,0% | -96,1% | redução |
| `seek-100` | 57,90 → 10,36 | 55,40 → 10,21 | -82,7% | -82,0% | redução |
| `encode-pass` | 1,80 → 0,19 | 1,06 → 0,12 | -89,5% | -89,4% | redução |
| `decode-pass` | 1,95 → 0,11 | 1,30 → 0,08 | -94,5% | -94,1% | redução |
| `decode-out` | 3,87 → 1,99 | 2,40 → 1,16 | -48,9% | -51,6% | redução |
| `decode-lz` | 56,76 → 56,73 | 33,24 → 32,83 | 0,4% | -0,7% | inconclusivo |
| `decode-bwt` | 189,07 → 191,76 | 122,81 → 119,16 | -4,4% | -1,5% | inconclusivo |
| `sha1` | 2,32 → 0,95 | 2,42 → 0,96 | -59,1% | -59,5% | redução |
| `sha1-byte` | 6,92 → 3,43 | 6,92 → 3,46 | -50,3% | -50,0% | redução |
| `aes` | 7,24 → 0,84 | 7,22 → 0,86 | -88,3% | -88,0% | redução |

### Custos e limites dos ganhos

O executável passou de 425.544 para 443.944 bytes, um aumento de 4,32%.
A biblioteca estática passou de 314.168 para 319.336 bytes, um aumento de 1,64%.

O pico de memória é o RSS do processo inteiro. A tabela registra cada aumento confirmado. Os valores em MiB são medianas por executável. As colunas percentuais usam as diferenças de cada par, de modo que um aumento percentual pequeno pode refletir apenas algumas páginas adicionais.

| Cenário | Série 1, A → B | Série 2, A → B | Variação 1 | Variação 2 | Resultado |
|---|---:|---:|---:|---:|---|
| `small-s0-t1` | 2,67 → 2,69 | 2,67 → 2,69 | 0,6% | 0,6% | aumento |

Na [compactação de 256 KiB em streaming com uma thread](final/idle.csv), o RSS aumentou 16 KiB nos dois conjuntos de medianas, de 2,671875 para 2,6875 MiB. O acréscimo de 0,585% veio acompanhado de quedas de 13,1% a 14,7% no tempo e de 19,2% a 22,7% na CPU. Mantivemos a alteração pelo benefício nessas duas métricas e pelo baixo custo absoluto de memória.

O tamanho de cada arquivo determinístico e seus bytes foram conferidos. A relação de compressão dessas cargas permaneceu idêntica.

## O que mudou no uso de recursos

Compilações instrumentadas contaram o trabalho em separado. Os tempos de espera e de posse da trava são somas entre threads na mesma execução. Reportamos a mediana de cinco execuções de escrita. O tempo total de espera dessas threads pode exceder a duração do comando. Os demais contadores vêm de uma execução por carga.

| Operação | Métrica | Base | Candidata |
|---|---|---:|---:|
| `history-10` | Aberturas de arquivo | 223 | 21 |
| `history-100` | Aberturas de arquivo | 403 | 201 |
| `readers-00-encrypted-t8` | Derivações Scrypt | 9 | 1 |
| `readers-s0-encrypted-t8` | Derivações Scrypt | 10 | 1 |
| `keys-00-encrypted-t8` | Derivações Scrypt | 9 | 1 |
| `shared-write-t8` | Reposicionamentos de saída | 24.000 | 10.446 |
| `shared-write-t8` | Espera pela trava, ms | 221,15 | 107,32 |
| `shared-write-t8` | Tempo sob a trava, ms | 63,56 | 30,39 |
| `many-write-t8` | Reposicionamentos de saída | 64 | 0 |
| `small-00-t8` | Threads de compactação iniciadas | 15 | 1 |
| `unchanged-t8` | Threads de compactação iniciadas | 15 | 0 |
| `add-blob-14-t8` | Capacidade da fila em posições | 15 | 8 |
| `add-blob-14-t8` | Máximo de posições ocupadas | 2 | 2 |

Os registros da [base](diagnostics/base.csv) e da [candidata](diagnostics/final.csv) também incluem o número de travas e os reposicionamentos de entrada. A [contagem de derivações](diagnostics/derivations.csv) separa o efeito de limitar leitores do reaproveitamento da chave. No caso com vários blocos e oito leitores, limitar leitores deixou as nove derivações intactas. A reutilização reduziu esse número para uma. Os diagnósticos de [deslocamentos](diagnostics/offsets.csv) e [cursor](diagnostics/cursor.csv) isolam a mudança na gravação. A escrita continua serializada para preservar a ordem, o descritor e a atualização dos metadados.

## O que funcionou em cada etapa

Cada linha compara a alteração com o último estado aceito. Os intervalos informam as duas medianas pareadas, arredondadas. Como as bases mudam, somar esses valores daria uma estimativa incorreta do efeito total. Os links abrem as medições das etapas. O [inventário](evidence.json) registra o estado usado em cada lado.

| Intervenção | Resultado que sustentou a decisão | Limite ou custo |
|---|---|---|
| [Resumo](stage/listing.csv) | Entre 100 mil arquivos, pedir os 10 ou 1.000 maiores reduziu o tempo em 4,4% a 5,0%. | O [ensaio no limite](stage/cutoff.csv) confirmou ganho com K de 6.250 entre 100 mil. Em 12.500 e 12.501 o resultado foi inconclusivo. Um oitavo das entradas é um limite conservador, sem evidência de ser o ponto ótimo. Acima disso a ordenação é integral. |
| [Leitores](stage/readers.csv) | Um bloco com senha e oito threads solicitadas levou cerca de 24% menos tempo e usou 83% menos CPU. | A seleção conta blocos distintos. Streaming continua sequencial e a quantidade anunciada na CLI continua sendo a solicitada. |
| [Chave da leitura](stage/key.csv) | Em 8 MiB cifrados com oito threads, o pico caiu de 140 para 29 MiB na primeira série. O tempo caiu 45% a 46%. | O contexto pertence a uma extração. Cada leitor confere o salt inteiro e recebe sua própria cópia da cifra. Não há cache entre comandos. |
| [Posições de fragmentos](stage/offsets.csv) | Com 12 mil referências a gravação inversa levou 34% a 36% menos tempo e a repetida, cerca de 51% menos. | A tabela custa quatro bytes por posição e acrescentou 0,4% a 0,6% de RSS na ordem direta com 12 mil fragmentos. Com [3 mil e 6 mil](stage/smaller-offsets.csv), o custo chegou a 1,55%. É dispensada em blocos com menos de 64 posições, saídas acima de 4 GiB menos um byte e em `-test`. Há alternativa por soma se faltar memória. |
| [Gravação](stage/writes.csv) | Na restauração compartilhada com oito threads o tempo caiu 36% a 37%. A escrita evita reposicionar o descritor quando o cursor já está correto. | Com [3 mil e 6 mil referências](stage/smaller-writes.csv), o tempo caiu de 33% a 44% em ordens não sequenciais. A trava ainda protege o arquivo, os metadados e a contabilização da escrita. Buracos e falhas exigem novo posicionamento. |
| [Atualizações](stage/idle.csv) | Sem conteúdo novo e com oito threads, a CPU caiu 29% a 34% e o pico, cerca de 15%. | O tempo foi inconclusivo. O tratamento do cabeçalho e o truncamento da transação vazia permanecem. |
| [Início sob demanda](stage/lazy.csv) | A CPU caiu 11% a 22% em arquivos de 256 KiB com oito threads. | As posições que não receberam trabalho ainda precisam sinalizar o fim à thread de escrita. Houve custo de RSS inferior a 1% em um caso com modelagem. |
| [Capacidade](stage/bounded.csv) e [reutilização](stage/reuse.csv) | Limitar a fila a uma posição por compressor reduziu o RSS em cerca de 36% em `00` e `10` com 64 MiB e oito threads. Reaproveitar buffers ao esvaziar a fila levou o pico de 137,1 a 56,7 MiB em `14`. | O ganho é principalmente de memória. O escritor continua a consumir blocos em ordem. |
| [Partes](stage/parts.csv) e [busca isolada](stage/seek.csv) | Em 200 versões divididas em 10 ou 100 partes, o tempo caiu 27% a 28% e 21%, respectivamente. | A tabela armazena os fins exclusivos acumulados no lugar dos tamanhos. O último fim é a sentinela para EOF, inclusive com partes vazias. |
| [Nomes](stage/names.csv) e [índice](stage/parser.csv) | Aceitar 100 de 50 mil nomes reduziu de 50.200 para 300 as alocações escalares da inserção e de 50.100 para 200 as da substituição. O tempo do analisador caiu 32% a 34%. | O filtro simples consumiu 1,4% a 2,2% mais CPU e 2,2% mais RSS nessa etapa. `-all` ainda constrói o caminho com versão antes de filtrar. |
| [Curingas](stage/glob.csv) e [rotina isolada](stage/glob-op.csv) | O comparador iterativo mantém a última estrela e pula inícios impossíveis do sufixo. A CLI com estrelas repetidas sem correspondência levou 10% a 11% menos tempo. | Em padrões simples o ganho isolado não se confirmou na CLI. O teste verifica 530.255 pares contra a regra recursiva e um nome de 65.535 bytes. |
| [Diretórios](stage/directories.csv) | A listagem de 12 mil arquivos aninhados levou cerca de 7% menos tempo com e sem filtro. | Uma pilha de iteradores cresce com a profundidade dos diretórios presentes. O RSS subiu 0,54% em listagens de 4 mil itens. |
| [Decodificação](stage/decode.csv) e [controles](stage/decode-op.csv) | A transferência direta de dados sem modelo reduziu o tempo de restauração em 63% a 64% no método `00` e 39% a 40% em `s0`. | Com PCOMP ativo, o programa ainda recebe cada byte. No controle `decode-out` o tempo subiu cerca de 8% em 17 de 21 pares nas duas séries, abaixo da consistência exigida. |
| [Codificação](stage/fill.csv) e [controles](stage/fill-op.csv) | Em 64 MiB de streaming o tempo caiu 49% a 51%. No método `00` a CPU caiu 24% a 25%. | A cópia termina na fronteira do quadro. Verificação ativa, mudança de quadro e fim de segmento mantêm o processamento individual. |
| [AES no ARM](stage/aes.csv) e [operação isolada](stage/aes-op.csv) | A cifra de pouco mais de 2 MiB levou 81% menos tempo. Em 32 MiB cifrados, a restauração levou 51% menos tempo com uma thread e 25% a 26% menos com oito. | O pico de memória subiu 0,12% a 0,16% na extração cifrada com uma thread. A expansão das chaves continua comum aos dois caminhos. |
| [Blocos completos do CTR](stage/ctr.csv) e [operação isolada](stage/ctr-op.csv) | A verificação dos limites por bloco reduziu o tempo isolado em 37% e o de extração em mais 5% a 10%. | O primeiro e o último bloco podem exigir a verificação individual dos bytes. |
| [SHA-1 no ARM](stage/sha1.csv) e [operações isoladas](stage/sha1-op.csv) | O tempo caiu 59% por blocos e 51% byte a byte. A atualização de 32 MiB sem senha levou 24% menos tempo. | A detecção de instruções ocorre uma vez por processo e por algoritmo. O código específico é restrito a macOS ARM64 com Clang. |

Antes de habilitar as instruções, repetimos o mesmo executável nos dois lados em [oito operações da CLI](stage/cipher-control.csv) e [três operações isoladas](stage/cipher-control-op.csv). As comparações não apontaram diferenças confirmadas. Por 2 MiB, AES-CTR custava cerca de 5,52 ms e SHA-1 por blocos, 1,76 ms. Essa medição orientou a ordem das mudanças.

## Alternativas descartadas

- Duas formas anteriores de limitar os leitores [aumentaram o tempo](stage/readers-retry.csv) em 3,1% a 3,2% ou [a CPU](stage/readers-scan.csv) em 2,8% a 4,0% na leitura simples de 8 MiB com uma thread. A contagem foi incorporada à seleção. Manter a chave [dentro do trabalho](stage/key-job.csv) também custou 2,8% a 3,6% no caso sem senha. O estado foi transferido para o escopo da operação.
- A primeira [busca iterativa](stage/glob-first-op.csv) encareceu a comparação literal. As tentativas com [sufixos](stage/glob-suffix.csv), [saltos](stage/glob-match.csv) e [controle de expansão em linha](stage/glob-noinline.csv) aumentaram o tempo em pelo menos um caso da CLI. Até a perda de 0,55% a 0,62% no índice filtrado foi suficiente para descartar uma variante. A versão mantida avança diretamente após o primeiro byte compatível.
- Duas variantes da codificação sem modelo melhoraram o streaming, mas os controles indicaram aumentos de 5,0% a 7,3% em [codificação com BWT](stage/store-op.csv) e de 1,4% a 1,7% em [decodificação LZ77](stage/framed-op.csv). Um controle pode mudar mesmo sem alteração direta no algoritmo medido. Os dados não identificam a causa exata. As duas variantes foram retiradas antes de medir a decodificação e reavaliar a codificação.
- A alimentação passou de bateria para tomada durante uma coleta de escrita. A comparação incompleta foi invalidada e refeita por inteiro na tomada. Os metadados de cada confronto indicam a fonte de energia observada.

## Ajustes após as comparações acumuladas

### Correção após a primeira comparação acumulada

As medições individuais deixaram passar um custo que só apareceu na combinação das mudanças. A [primeira comparação da CLI e do índice](review/combined-cli.csv) não indicou aumento confirmado de tempo. No entanto, a [primeira série de operações](review/combined-operations.csv) apontou uma perda de 1,79% e 1,51% na decodificação LZ77. Os 21 pares de cada série ficaram mais lentos. O ruído mediano do controle era 1,46%. Interrompemos a validação desse conjunto.

A inspeção do executável mostrou que o caminho com PCOMP continuava a chamar `PostProcessor::write` para cada byte, embora o programa já estivesse carregado. Essa chamada existia na base. As medições não permitem atribuir a ela, isoladamente, a origem da diferença. Duas mudanças reduziram o trabalho executado nesse caminho.

1. Decidir uma vez por chamada se a saída passa pelo programa eliminou a consulta ao estado para cada byte. O tempo do programa simples caiu de 15% a 16% no [teste isolado](stage/program-op.csv) e a restauração BWT levou de 9% a 11% menos tempo na [CLI](stage/program.csv). A [comparação com a base](review/posted.csv) ainda tinha as duas medianas de LZ77 ligeiramente acima da referência, sem confirmação.
2. Nos quadros sem modelagem, o decodificador passou a consumir diretamente os bytes já disponíveis. O cursor avança antes de cada chamada ao programa, preservando o que um consumidor observa durante uma falha de escrita. O tempo isolado caiu de 1,56% a 1,97% em [LZ77 e cerca de 41% no programa simples](stage/feed-op.csv). Na [restauração completa](stage/feed.csv) a contribuição isolada dessa segunda alteração foi inconclusiva.

O [confronto acumulado do codec](review/feed-codec-op.csv) deixou as duas medianas de LZ77 abaixo das da base, com variação de −0,73% e −0,82%. A direção se repetiu em 18 e 19 pares de 21. O resultado é inconclusivo pelo critério predefinido. O [conjunto histórico de 19 operações](review/feed-operations.csv) também foi medido novamente.

Na repetição histórica, a mediana pareada de LZ77 ficou 0,97% e 0,62% abaixo da base, com 19 e 18 pares favoráveis entre 21. Assim, a perda anterior deixou de se confirmar. As medições também não demonstram um ganho de velocidade em LZ77.

### Custo de memória encontrado na segunda comparação

A [segunda medição da listagem](review/feed-list.csv) encontrou crescimento no pico mesmo com tempo e CPU em queda. Ao pedir os 10 maiores entre 100 mil arquivos, a primeira série passou de 18,31 para 19,88 MiB. O aumento de aproximadamente 16 bytes por arquivo justificou incluir um caso de índice com os mesmos 26 bytes por nome dos dados da CLI. As entradas de 16 e 54 bytes das medições anteriores não exibiam o mesmo custo.

Ao atribuir o nome a uma string vazia, a política de crescimento da libc++ reservava espaço adicional. O mapa mantinha essa capacidade durante toda a listagem. Construir a string no comprimento definitivo depois de aplicar o filtro devolveu o pico a 18,31 MiB. Comparando as duas variantes, a [redução de memória](stage/exact.csv) ficou entre 7,8% e 7,9% nas seis listagens de 100 mil arquivos. Não houve aumento de tempo confirmado na CLI.

Na [medição do índice](stage/exact-op.csv), a inserção de 50 mil nomes de 26 bytes manteve as 150 mil alocações escalares e reduziu de 8.200.000 para 7.400.000 o total de bytes pedidos. A substituição manteve as 100 mil alocações e caiu de 2.600.000 para 1.800.000 bytes. Nos dois casos foram 16 bytes a menos por nome. As contagens ficam no campo `allocations` do arquivo `stage/exact-op/1/metadata.json` das [amostras](samples.zip). Os nomes rejeitados pelo filtro continuaram dispensando cópia.

Os 18 casos da medição isolada de tempo do índice foram inconclusivos. O benefício que justificou essa construção foi a redução confirmada de memória na aplicação completa.

Outro custo apareceu na [extração paralela sem senha](review/feed-read.csv). Com oito threads, os picos de memória ficaram de 8,5% a 14,0% acima da base para 8 MiB e de 6,7% a 8,6% acima para 32 MiB. O tempo e a CPU já tinham caído. O leitor começava com uma capacidade pequena e podia realocar o buffer várias vezes enquanto os demais leitores faziam o mesmo.

O ajuste usa o tamanho do primeiro bloco reservado por cada leitor quando a seleção exige o bloco inteiro e o tamanho declarado é de até 1 MiB. A capacidade inicial usa a próxima potência de dois e um byte de margem. A memória só é alocada quando o decodificador entrega bytes. O limite de saída e as verificações de tamanho e checksum são os mesmos. Blocos maiores ou parcialmente selecionados mantêm o crescimento sob demanda.

No [confronto com a etapa anterior](stage/buffers.csv), o pico para 8 MiB sem senha e oito threads caiu de 14,90 e 15,10 MiB para 10,94 MiB em ambas as séries. Para 32 MiB, caiu de 16,95 e 16,37 para cerca de 11,40 MiB. São reduções de 26,7% a 27,6% e de 30,5% a 31,8%, respectivamente. As 22 cargas desse confronto incluíram extrações parciais e um histórico com blocos de tamanhos diferentes. Nenhuma teve variação de tempo ou CPU confirmada.

Na [verificação com 38 cargas adicionais](stage/buffers-write.csv), 36 tiveram pico de memória menor e uma teve tempo menor. Considerando todas as 60 cargas da intervenção, nenhuma apresentou aumento confirmado de tempo, CPU ou memória.

### Construção das referências do índice

A [rodada seguinte](review/buffers-cli.csv) revelou uma regressão na inserção de 5 mil registros com 1.024 referências cada. O tempo passou de 0,909 para 0,968 ms e de 0,930 para 0,962 ms. A diferença pareada foi de 5,92% e 3,48%, acima do ruído de 2,52% e do teto de 3%. Houve aumento em 20 e 19 dos 21 pares. Em uma [medição anterior](review/feed-index-op.csv) já havia sinal de aumento, sem confirmação nas duas séries. A [outra parte da rodada](review/buffers-operations.csv) tinha passado. Interrompemos a comparação ao detectar a regressão.

Antes da correção, acrescentamos ao [contrato do índice](../../../tests/contract/archive.cpp) listas de 0, 1, 15, 16, 17, 64 e 1.024 referências com valores multibyte, endereços desalinhados, registros descartados e outro registro logo em seguida. As duas primeiras alternativas tiveram ganho em substituições com 64 referências. O efeito na inserção com 1.024 referências ficou inconclusivo tanto para a [leitura com endereço fixo](stage/records-op.csv) quanto para a [cópia em bloco](stage/contiguous-op.csv). Esta última também teve efeito inconclusivo na [CLI](stage/contiguous.csv).

A inspeção do código gerado pelo Clang mostrou que essas duas variantes ainda zeravam o vetor antes de preencher os elementos. A solução mantida valida o comprimento da lista, constrói o vetor com `std::from_range` a partir de uma visão dos identificadores e avança uma vez por registro. Cada elemento continua usando a mesma leitura little-endian sem pressupor alinhamento. Na compilação medida, a construção direta eliminou a etapa de zerar o vetor.

No [ensaio de seis operações](stage/range-op.csv), os 21 pares de cada série favoreceram a nova inserção com 1.024 referências. O tempo caiu 17,74% e 17,39% em relação à etapa anterior. A substituição com 1 e 64 referências também melhorou. Embora a substituição com 1.024 referências tenha medianas menores, a segunda série teve só 17 pares favoráveis. As [seis cargas da CLI](stage/range.csv) ficaram inconclusivas. A [matriz ampliada](final/index-op.csv) confronta todas essas operações com a base do ciclo.

### Conferência com a compilação limpa

Na [matriz histórica da versão final](final/all.csv), os 21 pares de cada série favoreceram a inserção de 5 mil entradas com 1.024 referências. O tempo caiu 15,66% e 15,43% em relação a `53a9dab`. A substituição dessa lista caiu 16,85% e 16,02%. A [decodificação LZ77 no conjunto histórico](final/operations.csv) teve medianas de −0,58% e −1,84%, com 18 e 15 pares favoráveis em 21. A variação ficou inconclusiva.

Ao repetir a medição do índice na [matriz ampliada](final/index-op.csv), a inserção com 1.024 referências melhorou em 20 dos 21 pares de cada série, com reduções de 19,49% e 14,79%. A substituição melhorou em todos os pares, com reduções de 15,66% e 17,27%. Dos 18 testes isolados do índice, cinco indicaram ganho de tempo e treze foram inconclusivos.

Durante parte do [ensaio isolado do codec](final/codec-op.csv), outras compilações e testes estavam ativos no mesmo Mac. A carga média de um minuto passou de 6,10 no início do controle para 9,55 no fim e terminou a segunda série em 7,77. São os campos `load` e `final_load` dos metadados. A alimentação permaneceu na tomada. As duas versões foram intercaladas em cada série. O tempo absoluto da base para decodificar LZ77 variou de 56,76 a 33,24 ms entre as séries. As diferenças pareadas de +0,39% e −0,71% ficaram inconclusivas. Também não há confirmação de ganho em BWT isolada. A codificação e a decodificação sem transformação, bem como as duas operações com programa de saída simples, favoreceram a candidata em todos os pares das duas séries.

A [listagem dos dez maiores entre 100 mil nomes](final/list.csv) voltou a 18,31 MiB na primeira série, o mesmo pico da base. Na [extração com oito threads sem senha](final/read.csv), o pico caiu 24,3% a 25,1% com 8 MiB e 22,3% a 25,3% com 32 MiB em relação à base. Em nenhum dos 26 casos desse grupo houve aumento confirmado do pico de memória.

Na [restauração completa com pós-processamento](final/codec.csv), o tempo com LZ77 caiu 2,55% e 5,46%, com sete e oito pares favoráveis em oito. A redução inclui toda a operação. Para BWT, as duas medianas de tempo subiram 3,73% e 2,57%. Houve seis e sete aumentos em oito pares e o controle A/A apresentou variação mediana absoluta de 4,52%. Os dois aumentos ficaram abaixo do ruído medido e o primeiro conjunto não atingiu sete pares. Abaixo registramos uma segunda medição para esclarecer esse sinal. O pico de memória dessa restauração caiu 1,58% em ambas as séries.

Uma [repetição independente das duas restaurações](review/repeat-transforms.csv) usou os mesmos binários e entradas, verificados pelos hashes, com novo controle e duas séries. A carga de um minuto ficou entre 3,53 e 3,66 nos registros de início e fim. Em BWT, o tempo voltou a subir em sete dos oito pares de cada série, com medianas de +5,89% e +3,18%. A segunda ficou abaixo da variação de 4,05% do novo controle. **Há sinal recorrente de possível perda em BWT**, ainda inconclusivo pela regra definida antes dos ensaios. Esse caso merece prioridade em medições mais longas. Em LZ77 as medianas caíram 1,32% e 1,31%, mas só cinco pares favoreceram a candidata na segunda série. O ganho de tempo da matriz principal não se confirmou de forma independente. As reduções no pico de memória voltaram a se confirmar em ambas as restaurações.

A repetição aparece em `review/` e ficou fora das contagens da matriz principal. Para reproduzi-la, execute `measure_cli_groups repeat-transforms transforms` no ambiente do [protocolo](method.md).

Repetimos também as [oito operações do codec](review/repeat-codec-op.csv) com um novo controle após a interferência observada na máquina. Cada série usa 21 pares com os mesmos métodos e binários. Os valores em ms abaixo correspondem ao tempo interno da operação. As colunas percentuais são medianas pareadas. O comando de reprodução é o mesmo do grupo `codec` em `isolated.py`, em outro diretório de saída.

| Cenário | Série 1, A → B | Série 2, A → B | Variação 1 | Variação 2 | Resultado |
|---|---:|---:|---:|---:|---|
| `encode-pass` | 0,97 → 0,11 | 1,05 → 0,12 | -88,6% | -89,2% | redução |
| `decode-pass` | 1,43 → 0,09 | 1,57 → 0,10 | -94,1% | -93,7% | redução |
| `encode-out` | 1,02 → 0,10 | 1,15 → 0,12 | -90,3% | -89,6% | redução |
| `decode-out` | 3,70 → 1,82 | 3,60 → 1,80 | -50,3% | -49,3% | redução |
| `encode-lz` | 5,73 → 5,67 | 5,76 → 5,68 | -3,6% | -3,8% | inconclusivo |
| `decode-lz` | 30,36 → 30,29 | 33,74 → 35,81 | -0,5% | 0,9% | inconclusivo |
| `encode-bwt` | 85,16 → 84,91 | 83,78 → 85,30 | 1,6% | -0,6% | inconclusivo |
| `decode-bwt` | 107,02 → 102,35 | 104,01 → 101,42 | -4,8% | -0,5% | inconclusivo |

## Validação funcional

Os testes e as medições usaram macOS 27.3 ARM64, Apple M5 de 10 núcleos e 32 GiB, Clang 21.0.0, libc++, C++23 e Python 3.13.13. O JIT foi desabilitado. O [protocolo de reprodução](method.md) apresenta os comandos, os limites das comparações e os arquivos de entrada.

- A compilação limpa passou. O executável coincidiu byte a byte com a última compilação incremental. Os 15 membros de `libzpaq.a` também coincidiram em nome e conteúdo. Os carimbos de data do arquivador diferiram. As compilações com `-Wall -Wextra` da base e da candidata não emitiram avisos.
- `make check` passou com 39 testes Python, os contratos internos e o consumidor C++23 compilado com o cabeçalho atual e com o original. A mesma suíte passou com `-DZPAQ_PORTABLE` e nas compilações instrumentadas com ASan e UBSan, TSan e LLVM Coverage. Os sanitizadores não emitiram diagnósticos.
- `make coverage-reference` voltou a executar o teste antigo e a suíte aplicável ao ZPAQ 7.15. Os 39 testes Python e os contratos públicos passaram também na versão de `9ab539f`. Não houve atualização de saídas esperadas.
- A matriz adicional de arquivos grandes passou nas 48 combinações de escrita e leitura. Foram sete métodos sem senha e um com senha, três configurações de escrita e duas de leitura. Os bytes determinísticos coincidiram. Na criação cifrada, o salt continua aleatório. Na atualização de uma cópia do mesmo arquivo cifrado, o resultado também foi comparado byte a byte.
- As saídas de SHA-1 e AES-CTR dos quatro consumidores, combinando os dois cabeçalhos com as duas compilações, coincidiram com os 249.595 bytes produzidos pela base. Os caminhos também foram comparados com a biblioteca de 7.15. A inspeção com `otool` confirmou instruções de AES e SHA-1 na versão nativa e a ausência delas na compilação portável.
- A consulta de capacidades foi testada em processos separados com acesso negado, resposta curta, instruções indisponíveis e cada capacidade liberada individualmente. As 23 alterações de produção mantidas foram reaplicadas em sequência sobre a base em um diretório temporário. A reconstrução coincidiu com o código atual.
- Sete [simulações de falha](../../../tests/support/extraction_faults.py) passaram. Cinco cobrem os limites de repetição após falta de memória e a recusa da tabela de deslocamentos. Duas confrontam escrita curta e falha de reposicionamento com a base. **Nas duas versões, uma gravação parcial pode deixar dados incompletos e retornar código zero.** O [catálogo](../../behavior/README.md) registra o efeito observado.
- Os roteiros recalcularam os relatórios antigos de C++23, inclusive a campanha inicial, e os 44 casos do ciclo de metaprogramação. Os dados, os resultados anteriores e o código de terceiros permaneceram intactos.

### Cobertura

| Área | Linhas | Ramos | Funções |
|---|---:|---:|---:|
| Aplicação, arquivamento e plataforma | 94,50% | 84,16% | 99,25% |
| Biblioteca e cabeçalho público | 91,38% | 80,99% | 99,56% |
| Código comum | 100,00% | 91,67% | 100,00% |
| divsufsort, terceiro | 66,20% | 52,41% | 81,08% |

Os pisos de 80% das linhas e 65% dos ramos foram superados em todas as áreas próprias. Os totais estão no [resumo atual](coverage.json) e na [medição da suíte sobre a versão 7.15](coverage-reference.json). A cobertura da tabela é a da compilação nativa. A validação funcional da alternativa portável foi separada.

### Alcance e limitações

Estes ensaios medem as cargas descritas no Mac usado, com arquivos temporários e o cache do sistema operacional ativo. Os resultados dependem dos dados, do dispositivo de armazenamento, da concorrência e da plataforma. As duas séries e o controle reduzem o efeito de variações de carga, mas não representam máquinas independentes. Um resultado inconclusivo não prova equivalência de desempenho. Windows, Linux, outras implementações de biblioteca padrão e o JIT x86 permanecem sem validação de execução neste ciclo.

### Pendências e próximos ensaios

- Tratar a escrita parcial em uma mudança funcional própria. Os testes atuais registram o código de saída e os bytes que a referência produz nesse caso. A correção exigirá definir a resposta da CLI para o arquivo incompleto.
- Para uma carga dominada por atualizações sem mudança ou pela listagem da última versão do índice, medir em dados representativos antes de projetar economia de tempo. Na matriz histórica, `unchanged` e `list-latest` economizaram CPU, mas os tempos não atingiram o critério de confirmação. Em `unchanged` também houve redução de 6,14% no pico de memória nas duas séries.
- Antes de considerar outra alteração de concorrência, repetir a restauração de arquivos compartilhados em discos com latências diferentes. Os contadores de espera descrevem a máquina usada. O bloqueio ainda reúne operações que precisam manter a ordem de gravação e o tratamento de erros.

## Evidências

- O [protocolo de reprodução](method.md) descreve os dados, comandos, controles, verificações e seleção dos casos.
- O [inventário](evidence.json) associa cada comparação aos dois estados, à decisão tomada e aos arquivos de medição. [Amostras](samples.zip) reúne os pares, os metadados e os resumos usados nos cálculos. [Etapas](stages.zip) contém as diferenças de produção e a indicação do estado anterior de cada hipótese.
- Os [resultados de validação](validation.json) identificam os binários, a biblioteca e as suítes. Os relatórios em CSV podem ser recalculados com `python3 tests/benchmarks/verify_performance.py`. Os primeiros dois diretórios, `stage` e `review`, registram experimentos intermediários. O diretório `final` compara o conjunto mantido com `53a9dab`.
- A [arquitetura](../../architecture/README.md) e o [catálogo de comportamento](../../behavior/README.md) descrevem os contratos preservados. O [guia da suíte](../README.md) relaciona os testes permanentes.
- As 210 comparações de tempo do conjunto final usam 194 nomes de cenário. As repetições adicionais são verificações independentes. As contagens da matriz principal usam o critério original, inclusive quando a repetição posterior ficou inconclusiva.
