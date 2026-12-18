# Arquitetura do ZPAQ 7.15

O executável reúne três camadas da aplicação e se liga a uma biblioteca estática. A aplicação, a biblioteca e os programas que incluem [libzpaq.h](../../libzpaq.h) exigem C++23. Os testes compilam dois consumidores em C++23, um com o cabeçalho atual e outro com o cabeçalho histórico de 7.15.

`StringBuffer::view()` reúne os bytes escritos e seu tamanho em um `std::span<const char>`, sem copiar ou avançar o cursor de leitura. Obtenha uma nova visão após modificar o buffer. O objeto precisa continuar vivo. Uma posição de escrita além da alocação, permitida por `resize()`, provoca um diagnóstico pelo callback de erro ao solicitar a visão.

| Camada | Responsabilidade | Dependências |
|---|---|---|
| [CLI](../../src/cli/) | Entrada do processo, conversão de argumentos, opções, ajuda, despacho, medição de tempo e código de saída | Arquivamento, plataforma e API pública |
| [Arquivamento](../../src/archive/) | Seleção, histórico, transações, leitura e escrita de arquivos, filas de trabalho | Plataforma, utilitários comuns e API pública |
| [Plataforma](../../src/platform/) | Arquivos, codificação, relógio, operações específicas de Windows e Unix e primitivas de sincronização | APIs de sistema e tipos comuns, incluindo o callback de erro da biblioteca |
| [Biblioteca](../../src/libzpaq/) | Formato ZPAQ, compressão, descompressão, modelos, criptografia e execução ZPAQL | C++, utilitários comuns, primitivas do sistema e divsufsort |
| [Utilitários comuns](../../src/common/) | Conversão decimal e leitura de inteiros com ordem de bytes explícita para a biblioteca e o arquivador | Biblioteca padrão de C++23 |
| [divsufsort](../../third_party/divsufsort/) | Ordenação de sufixos usada nas transformações | Implementação original com licença MIT |

## Ciclo de uma operação

1. A CLI cria uma instância de `Options` e interpreta os argumentos uma vez. As strings de argumentos continuam válidas até o fim do processo. O objeto guarda os hashes das senhas em buffers próprios e não admite cópia.
2. Para uma versão negativa, o despacho lê o histórico completo em um estado temporário e converte a versão para uma posição absoluta. Cada comando começa com um novo `ArchiveState`. O índice zero dos vetores de versões e de fragmentos é reservado.
3. O leitor identifica o formato incremental ou streaming. No formato incremental, lê cabeçalhos de transação C, salta dados D, interpreta tabelas de fragmentos H e aplica índices de arquivos I. A posição retornada delimita onde a próxima atualização pode começar. A ordem e as condições de recuperação do leitor original foram mantidas.
4. A seleção compartilha regras de nomes, inclusão, exclusão e renomeação. As entradas locais e arquivadas vivem em mapas separados. Blocos e filas guardam iteradores desses mapas durante o processamento. O estado não é copiável.
5. A aplicação fornece `libzpaq::error` e a implementação de `print_progress` declarada em `archive/progress.h`. Os comandos mantêm as mensagens específicas de cada operação junto ao ponto em que são produzidas. A biblioteca pode ser ligada a outro consumidor que forneça o próprio tratamento de erro.

## Limites de leitura e escrita

O conceito interno `WireWord` delimita as leituras de inteiros sem sinal de 16, 32 ou 64 bits. A ordem dos bytes pertence ao formato de cada campo. A cópia com `memcpy` continua permitindo entradas desalinhadas. Na escrita, `puti<N>` aceita de 1 a 8 bytes e começa pelo menos significativo. Isso inclui os atributos de 3 e 5 bytes. Se faltar espaço, os bytes aceitos antes do erro permanecem no buffer.

O leitor recebe uma visão de cada bloco descomprimido. A tabela H valida o tamanho do bloco antes de percorrer os fragmentos. No índice I, a busca pelo terminador do nome examina no máximo 65.536 bytes dentro do bloco. O leitor valida os tamanhos dos atributos e dos identificadores de fragmentos antes de consumir cada campo, mesmo quando um filtro dispensa a entrada.

`readMetadata` usa `std::expected` para devolver o diagnóstico à função que aplica o registro. A aplicação continua a chamar `libzpaq::error` e a tratar a falha no limite do bloco. Um registro completo substitui o anterior, inclusive em caso de exclusão. Enquanto as chaves selecionadas estiverem em ordem crescente ou decrescente, o leitor sugere a posição vizinha para `insert_or_assign`. Ao mudar a direção, deixa a busca a cargo do mapa pelo restante do bloco.

Na adição, uma visão dos bytes ainda disponíveis no buffer de entrada de 4 KiB atravessa os limites dos fragmentos. O fim da entrada só ocorre quando a próxima leitura não produz bytes. Na extração, cada verificação de SHA-1 consome um fragmento da visão do bloco. O tamanho declarado precisa caber nos bytes restantes.

`OutputArchive::write` copia trechos contíguos para o buffer de 64 KiB. Ao preenchê-lo exatamente, mantém os bytes pendentes até a próxima escrita, uma descarga explícita, um reposicionamento ou o fechamento. A destruição após uma falha continua descartando a parte pendente.

Os campos do diário usam ordem de bytes little-endian. SHA e AES leem palavras big-endian. As leituras usam `memcpy` para aceitar endereços desalinhados e `std::byteswap` quando aplicável. O índice de deduplicação continua interpretando o prefixo do hash na ordem nativa, válida apenas em memória.

## Operações e concorrência

- **Adição.** `add` identifica o destino e o índice, valida método e tamanhos, ordena candidatos e coordena a atualização. `Update` reúne os parâmetros e contadores desse trabalho. O empacotamento usa `FragmentIndex` para consultar hashes e enfileira os blocos. Em streaming, os arquivos seguem diretamente para a fila.
- **Confirmação do histórico.** O cabeçalho provisório mantém o tamanho negativo enquanto os dados estão pendentes. Os compressores processam blocos em paralelo. Uma thread de escrita esvazia a fila em ordem. Após o término das threads, a adição escreve as tabelas e o índice e substitui o cabeçalho provisório. Uma atualização sem mudanças pode ser truncada.
- **Extração.** A seleção marca arquivos e fragmentos necessários antes da execução das threads. `ExtractJob` mantém referências ao estado e às opções até a conclusão das threads. Os mutexes separam a reserva de blocos da escrita dos arquivos. A verificação de integridade precede a restauração dos dados de cada bloco. Segmentos de streaming seguem o fluxo sequencial.
- **Índices e reempacotamento.** `repack` concentra cópia integral, criação de índice e seleção de blocos. `journal` compartilha a escrita de cabeçalhos e entradas com a adição. Uma alteração só de metadados pode reutilizar a lista de fragmentos anterior.
- **Listagem.** A operação agrega tamanhos por diretório, ordena as entradas para comparação e resumo, e calcula as estatísticas de deduplicação.

### Propriedade e sincronização

`CompressJob` possui uma fila de tamanho fixo com `2 × threads − 1` posições. Cada posição tem um trabalhador e dois semáforos. Dois semáforos compartilhados contam as posições livres e limitam as compressões ativas ao número solicitado. A thread de escrita consome as posições em ordem. O fim normal recebe um marcador vazio por posição. Na saída por exceção, inclusive durante a criação das threads, o proprietário cancela as esperas e aguarda os trabalhadores antes de liberar os buffers.

`Semaphore::wait` verifica o contador e o cancelamento sob o mesmo mutex após cada despertar. O cancelamento libera as esperas sem consumir uma permissão. `ThreadGroup` reúne as threads que a operação precisa aguardar ao sair do escopo.

Na extração de blocos indexados, a thread chamadora executa uma das tarefas de descompressão. O total de trabalhadores continua sendo o de `-threads`. Se houver segmentos de streaming selecionados, a chamadora se dedica à leitura sequencial e inicia todos os trabalhadores em segundo plano.

`ExtractJob::selectBlock` reserva o trabalho. O mutex de estado também protege o máximo de memória, os contadores e os diagnósticos. A descompressão e a verificação dos hashes ocorrem fora dele. O mutex de escrita protege o arquivo aberto e o progresso de cada entrada. Quando ambos são necessários, a escrita adquire o mutex de estado por um intervalo curto.

`FileHandle` fecha cada arquivo sob sua responsabilidade, inclusive quando uma exceção interrompe o processamento. A restauração de atributos recebe a propriedade por `release()`. A gravação da cauda de `OutputArchive` depende do fechamento explícito. O destrutor libera o arquivo sem confirmar dados pendentes. O objeto AES usa propriedade exclusiva.

No índice, o mapa mantém a ordenação por nome e os iteradores usados pelos blocos. A listagem reserva espaço para as entradas internas visíveis e as externas. O cálculo de tamanhos dos diretórios também conta as entradas vigentes, sem outra passagem pelo mapa.

O relógio monotônico mede duração e progresso. Datas de transações e arquivos continuam usando o calendário original.

## Biblioteca

As fórmulas inteiras de `predictor.cpp` e `packing.cpp` geram tabelas `constexpr`. O preditor continua copiando as duas tabelas no primeiro uso de um modelo. Em `compressor.cpp`, a verificação `consteval` confere os comprimentos e terminadores dos três modelos embutidos. O leitor continua validando os cabeçalhos recebidos em tempo de execução.

Em `transforms.cpp`, `LZBuffer::fill` trata BWT separadamente. Para LZ77, a disponibilidade do vetor inverso de sufixos determina a escolha entre duas versões de `fillLz` no início de cada preenchimento do buffer. A busca e a atualização do índice variam com `if constexpr`. Os dois caminhos compartilham a decisão final entre emitir uma correspondência e acumular literais.

`Array<T>` continua usando memória contígua inicializada com zeros. A busca de uma posição alinhada por `std::align` começa no segundo byte da alocação para manter o deslocamento entre 1 e 64. A desalocação recupera o início da região original. `StringBuffer` mantém a troca de buffers sem cópia.

`compression` divide a entrada em blocos e seleciona o método. `config` gera a configuração e `transforms` aplica LZ77, BWT e E8E9. `compressor` controla o ciclo de blocos e segmentos. `codec` contém o codificador, o decodificador, o pós-processamento e a leitura de segmentos. Depois de carregar o cabeçalho, `Decompresser::decompress` escolhe uma vez por chamada entre saída direta e execução do programa PCOMP. Os dois caminhos compartilham o laço de leitura e a detecção do fim de segmento. Os módulos de compilação, máquina ZPAQL, predição e componentes preservam as tabelas e os algoritmos originais.

`jit` concentra a montagem x86, a memória executável e a escolha entre código gerado e interpretador. Com `NOJIT`, as chamadas usam o interpretador. `ZPAQL::interpret` compartilha a implementação das instruções entre dois modos selecionados na compilação. A execução normal segue até `HALT`. O método `execute()` avança uma instrução por vez para os consumidores que implementam o rastreamento por `ZPAQL::step`.

`hash`, `crypto` e `io` oferecem as funções comuns. Os cabeçalhos privados permanecem sob `src`. O corpo de divsufsort, incluindo seu aviso de licença, foi transferido integralmente. As chamadas que dependiam da macro MAX dessa implementação agora usam `std::max` com os mesmos tipos.

## Compilação

O Makefile compila cada unidade com dependências de cabeçalho geradas pelo compilador e cria `libzpaq.a` com o arquivador do sistema. O executável e os consumidores de teste são ligados separadamente. Os comandos antigos que compilavam os dois arquivos monolíticos foram substituídos por `make`. O executável e a página de manual continuam sendo os itens instalados por `make install`.
