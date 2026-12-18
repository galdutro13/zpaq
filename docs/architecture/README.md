# Arquitetura do ZPAQ 7.15

O executável reúne três camadas da aplicação e se liga a uma biblioteca estática. O ponto de entrada público da biblioteca continua sendo [libzpaq.h](../../libzpaq.h). A declaração de cada classe pública, seus membros e os valores padrão foram preservados. A única mudança no cabeçalho é a instrução de ligação.

| Camada | Responsabilidade | Dependências |
|---|---|---|
| [CLI](../../src/cli/) | Entrada do processo, conversão de argumentos, opções, ajuda, despacho, medição de tempo e código de saída | Arquivamento, plataforma e API pública |
| [Arquivamento](../../src/archive/) | Seleção, histórico, transações, leitura e escrita de arquivos, filas de trabalho | Plataforma e API pública |
| [Plataforma](../../src/platform/) | Arquivos, codificação, relógio, operações específicas de Windows e Unix e primitivas de sincronização | APIs de sistema e tipos comuns, incluindo o callback de erro da biblioteca |
| [Biblioteca](../../src/libzpaq/) | Formato ZPAQ, compressão, descompressão, modelos, criptografia e execução ZPAQL | C++, primitivas do sistema e divsufsort |
| [divsufsort](../../third_party/divsufsort/) | Ordenação de sufixos usada nas transformações | Implementação original com licença MIT |

## Ciclo de uma operação

1. A CLI cria uma instância de `Options` e interpreta os argumentos uma vez. As strings de argumentos continuam válidas até o fim do processo. O objeto guarda os hashes das senhas em buffers próprios e não admite cópia.
2. Para uma versão negativa, o despacho lê o histórico completo em um estado temporário e converte a versão para uma posição absoluta. Cada comando começa com um novo `ArchiveState`. O índice zero dos vetores de versões e de fragmentos é reservado.
3. O leitor identifica o formato incremental ou streaming. No formato incremental, lê cabeçalhos de transação C, salta dados D, interpreta tabelas de fragmentos H e aplica índices de arquivos I. A posição retornada delimita onde a próxima atualização pode começar. A ordem e as condições de recuperação do leitor original foram mantidas.
4. A seleção compartilha regras de nomes, inclusão, exclusão e renomeação. As entradas locais e arquivadas vivem em mapas separados. Blocos e filas guardam iteradores desses mapas durante o processamento. O estado não é copiável.
5. A aplicação fornece `libzpaq::error` e a implementação de `print_progress` declarada em `archive/progress.h`. Os comandos mantêm as mensagens específicas de cada operação junto ao ponto em que são produzidas. A biblioteca pode ser ligada a outro consumidor que forneça o próprio tratamento de erro.

## Operações e concorrência

- **Adição.** `add` identifica o destino e o índice, valida método e tamanhos, ordena candidatos e coordena a atualização. `Update` reúne os parâmetros e contadores desse trabalho. O empacotamento usa `FragmentIndex` para consultar hashes e enfileira os blocos. Em streaming, os arquivos seguem diretamente para a fila.
- **Confirmação do histórico.** O cabeçalho provisório mantém o tamanho negativo enquanto os dados estão pendentes. Os compressores processam blocos em paralelo. Uma thread de escrita esvazia a fila em ordem. Após o término das threads, a adição escreve as tabelas e o índice e substitui o cabeçalho provisório. Uma atualização sem mudanças pode ser truncada.
- **Extração.** A seleção marca arquivos e fragmentos necessários antes da execução das threads. `ExtractJob` mantém referências ao estado e às opções até a conclusão das threads. Os mutexes separam a reserva de blocos da escrita dos arquivos. A verificação de integridade precede a restauração dos dados de cada bloco. Segmentos de streaming seguem o fluxo sequencial.
- **Índices e reempacotamento.** `repack` concentra cópia integral, criação de índice e seleção de blocos. `journal` compartilha a escrita de cabeçalhos e entradas com a adição. Uma alteração só de metadados pode reutilizar a lista de fragmentos anterior.
- **Listagem.** A operação agrega tamanhos por diretório, ordena as entradas para comparação e resumo, e calcula as estatísticas de deduplicação.

## Biblioteca

`compression` divide a entrada em blocos e seleciona o método. `config` gera a configuração e `transforms` aplica LZ77, BWT e E8E9. `compressor` controla o ciclo de blocos e segmentos. `codec` contém o codificador, o decodificador, o pós-processamento e a leitura de segmentos. Os módulos de compilação, máquina ZPAQL, predição e componentes preservam as tabelas e os algoritmos originais.

`jit` concentra a montagem x86, a memória executável e a escolha entre código gerado e interpretador. Com `NOJIT`, as chamadas usam o interpretador. `hash`, `crypto` e `io` oferecem as funções comuns. Os cabeçalhos privados permanecem sob `src`. O corpo de divsufsort, incluindo seu aviso de licença, foi transferido integralmente. As chamadas que dependiam da macro MAX dessa implementação agora usam `std::max` com os mesmos tipos.

## Compilação

O Makefile compila cada unidade com dependências de cabeçalho geradas pelo compilador e cria `libzpaq.a` com o arquivador do sistema. O executável e os consumidores de teste são ligados separadamente. Os comandos antigos que compilavam os dois arquivos monolíticos foram substituídos por `make`. O executável e a página de manual continuam sendo os itens instalados por `make install`.
