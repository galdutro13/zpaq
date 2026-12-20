# Tempo, CPU e pico de memória por série

O cálculo repete em separado a decisão pareada para tempo, CPU e RSS. Em cada métrica compara a mediana percentual de cada série com o ruído do controle e confere a direção em pelo menos 7 de 8 pares da CLI ou 19 de 21 da biblioteca. Aquecimentos ficam fora. Um tempo de CPU nulo deixa essa métrica sem classificação. O pico de memória sempre abrange o processo inteiro.

A tabela usa a ordem redução, aumento, inconclusivo e sem classificação. Cada resultado compara a segunda configuração com a primeira. A coluna de trocas conta aumentos confirmados de tempo de até 3% na pior série acompanhados de redução confirmada de pelo menos 10% em ambas as séries de CPU ou de RSS. A troca descreve o custo e permanece fora da aprovação de velocidade.

| Comparação | Casos | Tempo | CPU | RSS | Trocas |
|---|---:|---|---|---|---:|
| D/E | 72 | 22 / 0 / 50 / 0 | 21 / 0 / 51 / 0 | 33 / 20 / 19 / 0 | 0 |
| A/E | 72 | 65 / 0 / 7 / 0 | 65 / 0 / 7 / 0 | 17 / 52 / 3 / 0 | 0 |

## Maiores aumentos confirmados de memória na comparação D/E

| Interface | Dados | Nível | Operação | Série 1, MiB | Série 2, MiB | S1, % | S2, % |
|---|---|---:|---|---:|---:|---:|---:|
| cli | records | 1 | c | 0,422 | 0,406 | 3,571 | 3,437 |
| cli | records | 2 | c | 0,406 | 0,406 | 3,359 | 3,359 |
| cli | random | 5 | c | 0,391 | 0,414 | 0,413 | 0,438 |
| cli | records | 5 | c | 0,375 | 0,375 | 0,332 | 0,332 |
| cli | records | 4 | c | 0,375 | 0,352 | 2,647 | 2,479 |
| cli | records | 3 | c | 0,336 | 0,359 | 2,370 | 2,534 |
| cli | source | 1 | c | 0,336 | 0,328 | 4,659 | 4,545 |
| cli | source | 5 | c | 0,289 | 0,273 | 0,302 | 0,285 |

[Tabela completa](recursos.csv). Os campos delta são medianas de diferenças emparelhadas da candidata em relação à referência. Valores positivos indicam aumento. A tabela usa c para compressão e d para descompressão. O RSS inclui buffers, pilhas e código residente. O ensaio não atribui a mudança a uma alocação específica.
