# Correções funcionais do ZPAQ

Esta matriz acompanha os 37 defeitos iniciais e as três hipóteses da revisão de `a755a3e`. Os [resultados históricos da versão 7.15](../behavior/README.md) continuam disponíveis para comparação. A suíte mantém a comparação dos bytes produzidos para entradas válidas e explicita as mudanças de comportamento nos testes que também executam a referência.

## Integridade e recuperação

| Prioridade | Achado | Comportamento protegido | Teste |
|---|---|---|---|
| P0 | F01 | Antes de apagar ou substituir um destino, `-index` e `-repack` verificam se ele é a própria entrada, inclusive por nome equivalente, link físico ou outra parte. | [Identidade das saídas](../../tests/fixes/test_integrity.py) |
| P0 | F02 | A CLI recusa `-until` vazio ou sem um valor válido. O zero explícito continua selecionando o reinício do histórico. | [Validação do histórico](../../tests/fixes/test_integrity.py) |
| P1 | F03 | `-test` descomprime e verifica os dados mesmo com opções de índice e reempacotamento. Nenhuma saída é criada ou substituída. | [Verificação sem escrita](../../tests/fixes/test_integrity.py) |
| P1 | F04 | Erros de leitura do índice chegam ao código de saída. A recuperação parcial continua disponível. A atualização e a geração de novas saídas a partir de um índice incompleto são recusadas. | [Cortes no índice](../../tests/fixes/test_integrity.py) |
| P1 | F05 | A leitura diferencia fim normal, erro de E/S e divergência no tamanho. O arquivo incompleto é omitido, preservando a versão anterior e as entradas independentes. | [Falhas de leitura](../../tests/support/read_faults.py) |
| P1 | F06 | O gravador verifica escritas, posições e fechamento. Uma falha interrompe a fila, desfaz o acréscimo ou descarta a nova parte e evita confirmar apenas o índice remoto. | [Limites de escrita e repetição](../../tests/fixes/test_writes.py) |
| P1 | F07 | A extração só contabiliza trechos gravados com sucesso. Falhas de abertura, escrita, reposicionamento ou fechamento impedem a confirmação da cópia. | [Limites reais](../../tests/fixes/test_writes.py) e [falhas induzidas](../../tests/support/extraction_faults.py) |
| P1 | F08 | Falhas de enumeração interrompem a atualização antes de inferir exclusões. Uma pasta realmente vazia continua registrando a remoção. | [Diretório inacessível](../../tests/fixes/test_selection.py) |
| P1 | F09, F11 | A seleção aplica os filtros aos nomes externos antes de renomear. O mapeamento respeita componentes e barras finais, inclusive com prefixos semelhantes. | [Seleção e renomeação](../../tests/fixes/test_selection.py) |
| P1 | F10 | Destinos conflitantes são detectados antes da escrita. O macOS consulta a distinção de caixa do volume e normaliza nomes Unicode com CoreFoundation. | [Colisões com uma e quatro threads](../../tests/fixes/test_selection.py) |
| P1 | F12–F14 | Atualizações multipartes rejeitam `-until`, cauda interrompida e retorno da numeração à parte zero. | [Limites das partes](../../tests/fixes/test_updates.py) |
| P1 | F15 | Um índice isolado continua podendo ser listado. Operações que precisam dos dados recusam o índice como arquivo de dados. | [Índice isolado e atualização de metadados](../../tests/fixes/test_updates.py) |
| P1 | F16 | A atualização trava o histórico antes da leitura. A criação exclusiva protege saídas novas. A operação recusada por disputa pode ser repetida. | [Inclusões concorrentes](../../tests/fixes/test_updates.py) |
| P1 | F17 | Iniciar um bloco por nível ou HCOMP compilado descarta o pós-processador do bloco anterior. | [Contrato independentBlocks](../../tests/contract/library.cpp) |
| P1 | F18, F19 | A simulação com saída vazia preserva o índice. Reiniciar um arquivo em streaming produz os mesmos bytes que criar um arquivo novo. | [Simulação e reinício](../../tests/fixes/test_updates.py) |

## Compatibilidade e casos de limite

| Prioridade | Achado | Comportamento protegido | Teste |
|---|---|---|---|
| P2 | F20 | A consulta de tamanho precisa ter sucesso antes da leitura. Exceções nas threads são entregues ao chamador depois da sincronização. | [Limite de descritores](../../tests/fixes/test_writes.py) |
| P2 | F21, F30 | O calendário UTC usa aritmética de 64 bits e valida dia, mês e horário. O último segundo de 2999 não admite uma versão posterior. | [Calendário e seleção por data](../../tests/fixes/test_time.py) |
| P2 | F22 | No streaming, os comentários fornecem o tamanho dos segmentos, a data e os atributos do arquivo. O leitor aceita entradas antigas sem esses campos. | [Restauração](../../tests/fixes/test_restoration.py) e [leitura cruzada](../../tests/compatibility/test_interop.py) |
| P2 | F23 | A criação de diretórios comunica erros e preserva o arquivo comum que ocupa o destino. | [Tipo do destino e permissões](../../tests/fixes/test_restoration.py) |
| P2 | F24 | A leitura de campos fixos reúne os bytes de partes consecutivas, inclusive com partes vazias. | [Cabeçalhos divididos](../../tests/fixes/test_restoration.py) |
| P2 | F25–F27 | A verificação executa o PCOMP explícito. `compressBlock` usa todo o buffer escrito. Cada segmento inicia sua própria contagem e verificação. | [Contratos explicitPostprocessor, blockInputRange e independentChecksums](../../tests/contract/library.cpp) |
| P2 | F28, F29 | A CLI valida abreviações e operandos antes da extração. Recusa filtros em cópia integral e `-index` com `-until`. Use `./-nome` para um nome de saída iniciado por hífen. | [Opções da CLI](../../tests/fixes/test_options.py) |
| P2 | F31 | `make clean` remove as variantes em `build/jit-a64/local` e preserva os resultados vizinhos. | [Limpeza em uma árvore temporária](../../tests/fixes/test_build.py) |
| P2 | F32 | A parte de dados e o índice novo precisam de destinos diferentes. | [Identidade do índice](../../tests/fixes/test_updates.py) |
| P3 | F33 | A estimativa da tabela de fragmentos evita deslocamentos além da largura do inteiro. | [Expoentes grandes](../../tests/fixes/test_options.py) |
| P3 | F34, F35 | Em DEBUG, o contrato desliga a saída antes de reinicializar a máquina. A primeira escrita após `resize` reserva espaço, respeitando o limite do buffer. | [Contratos execute e bufferView](../../tests/contract/library.cpp) |
| P3 | F36 | Um método personalizado inválido produz o diagnóstico do compilador também em DEBUG. | [Diagnóstico do método](../../tests/contract/test_cli.py) |
| P3 | F37 | A largura de `-all` é mínima. Versões com mais dígitos conservam o resumo da raiz. | [Listagem de versões](../../tests/fixes/test_options.py) |

## Investigação complementar de H1, H2 e H3

- **H1 · P2 · Confirmada.** A conversão anterior de `a😀.txt` produzia `a.txt` na leitura e seis bytes para o emoji na escrita. O [conversor](../../src/platform/utf16.h) agora reúne [pares UTF-16](https://learn.microsoft.com/en-us/windows/win32/intl/surrogates-and-supplementary-characters) em quatro bytes UTF-8. O Windows reconhece também pares gravados como duas sequências de três bytes, inclusive ao filtrar e atualizar entradas antigas. Os argumentos de senha mantêm os bytes usados pelo ZPAQ 7.15 no Windows.
- **H2 · P2 · Confirmada.** A abertura inicial com `OPEN_ALWAYS` preservava o comprimento anterior. Para uma saída de três bytes sobre dez, restavam sete bytes. Os modos [WB e WBPLUS](../../src/platform/filesystem.cpp) usam `CREATE_ALWAYS` conforme o [contrato de CreateFileW](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilew). Reabrir para gravar outros blocos preserva o conteúdo. A criação exclusiva continua recusando arquivos existentes.
- **H3 · P3 · Descartada como defeito.** Pelo [manual de add](../../zpaq.pod#L76), a comparação considera permissões quando já estavam salvas. Após `-noattributes`, alterar só o modo de 0600 para 0700 preserva o arquivo de backup byte a byte, inclusive com `-force`. Alterar a data grava 0700 e reutiliza o fragmento. Alterações posteriores apenas no modo passam a criar versões. A referência 7.15 e a versão atual passaram pelo mesmo [teste de transição](../../tests/fixes/test_updates.py).

Os [contratos C++](../../tests/contract/archive.cpp) verificam o conversor com unidades de 16 bits e os modos locais de abertura. Os [testes de CLI](../../tests/fixes/test_platform.py) verificam nomes, seleção, cardinalidade, conteúdo, tamanho e data com os métodos `00` e `s0`. O ensaio local em macOS usou um adaptador de `CreateFileW` para observar o efeito das opções do Windows. A execução nativa no Windows com NTFS continua pendente. Para repetir os testes de CLI nesse ambiente, defina `ZPAQ_TEST_BINARY` com o caminho absoluto do executável, `ZPAQ_CAPTURE=0` e `PYTHONPATH=tests`, e execute `python -m unittest discover -s tests/fixes -p test_platform.py -v`.

## Reprodução local

`make check` inclui a suíte `check-fixes` e os contratos C++. A [lista de alvos](README.md) cobre compatibilidade, cobertura e sanitizadores. Os testes de permissões requerem um usuário comum. Os limites de recursos são aplicados apenas aos processos filhos.

Para testar com as asserções habilitadas, use um diretório separado.

```sh
make -j4 CXX=clang++ BUILD=build/debug BIN=build/debug/zpaq \
  LIB=build/debug/libzpaq.a CPPFLAGS=-DDEBUG CXXFLAGS='-O1 -g' check
```

Em macOS com Clang, as injeções adicionais compilam trechos em diretórios temporários. A variante nativa requer Apple Silicon.

```sh
make -j4 CXX=clang++ check
python3 tests/support/extraction_faults.py
python3 tests/support/read_faults.py
make -j4 CXX=clang++ check-jit-a64
python3 tests/support/read_faults.py --native
```

## Consequências operacionais

- O código 1 pode indicar recuperação parcial. Confira a lista de arquivos incompletos. Uma saída parcial pode permanecer em disco.
- Uma inclusão comum escreve no fim do arquivo. Ao substituir versões existentes com `-until`, a operação prepara uma cópia do prefixo preservado no mesmo diretório e publica o resultado após o fechamento. Reserve espaço para essa saída. A substituição muda a identidade do arquivo e outros links físicos continuam apontando para a versão anterior.
- A trava coordena processos que respeitam o bloqueio do sistema de arquivos. Os testes cobrem falhas devolvidas pelo sistema operacional durante a execução. Interrupção de energia e persistência simultânea de dois arquivos após uma queda ficam fora dessa garantia.
