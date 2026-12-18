# Referências de comportamento

As amostras foram produzidas a partir de `9ab539f644e364f0d92e2918b90ce2534c75653f` no macOS arm64, Apple Clang 21, com `-Dunix -DNOJIT -O3 -march=native`. O utilitário [reference.py](../support/reference.py) extrai os fontes pelo identificador completo e usa o Makefile do próprio commit. Os dados são sintéticos.

Cada JSON contém os argumentos, o código de saída, stdout e stderr. O executor fixa o locale em C, usa UTC e cria os arquivos de teste com data de modificação padrão de 1º de janeiro de 2020 à meia-noite UTC. A data padrão de transação para os casos determinísticos é 2 de janeiro de 2020, com o fim do dia assumido pela CLI. O [comparador](../support/case.py) registra as normalizações de tempo, data de compilação e quantidade de processadores. Os caminhos relativos mantêm os nomes estáveis.

| Amostra binária | Origem |
|---|---|
| `single.zpaq` | Operação de [create.json](create.json) sobre um arquivo `f` com os bytes de `first` seguidos de LF |
| `history.zpaq` | Duas transações efetivas com repetição de conteúdo, alteração e exclusão, construídas por `test_history` |
| `index.zpaq` | Índice gerado a partir de `single.zpaq` com [test-index.json](test-index.json) |
| `unnamed.zpaq` | Saída binária de `library.cpp --unnamed` ligado à biblioteca original, método 0 e nome de segmento vazio |

A suíte normal lê essas amostras e falha diante de divergências. Para criar novas amostras, a opção explícita `--capture` de [run.py](../run.py) exige o executável de referência e usa criação exclusiva. Uma captura de um grupo que já tenha amostras exige uma cópia isolada com diretório de amostras vazio ou previamente preparado com as dependências de leitura. Revisar o resultado e sua origem antes de incorporar qualquer nova referência.
