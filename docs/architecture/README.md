# Arquitetura do ZPAQ 7.15

O executável reúne três camadas da aplicação e se liga a uma biblioteca estática. A aplicação, a biblioteca e os programas que incluem [libzpaq.h](../../libzpaq.h) exigem C++23. Os testes compilam dois consumidores em C++23, um com o cabeçalho atual e outro com o cabeçalho histórico de 7.15.

`StringBuffer::view()` reúne os bytes escritos e seu tamanho em um `std::span<const char>`, sem copiar ou avançar o cursor de leitura. Obtenha uma nova visão após modificar o buffer. O objeto precisa continuar vivo. Uma posição de escrita além da alocação, permitida por `resize()`, provoca um diagnóstico pelo callback de erro ao solicitar a visão.

| Camada | Responsabilidade | Dependências |
|---|---|---|
| [CLI](../../src/cli/) | Entrada do processo, leitura dos argumentos, opções, ajuda, despacho, medição de tempo e código de saída | Arquivamento, plataforma e API pública |
| [Arquivamento](../../src/archive/) | Seleção, histórico, transações, leitura e escrita de arquivos, filas de trabalho | Plataforma, utilitários comuns e API pública |
| [Plataforma](../../src/platform/) | Arquivos POSIX, bloqueio de atualização, relógio, normalização de destinos no macOS e sincronização | APIs de sistema e tipos comuns, incluindo o callback de erro da biblioteca |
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

`InputArchive` registra o limite final exclusivo de cada parte. Quando há várias, uma busca binária encontra a primeira cujo limite supera a posição absoluta. No fim do arquivo, a referência é a última parte, mesmo se estiver vazia. O leitor só reabre o arquivo quando a parte muda e continua usando a posição absoluta para o AES-CTR.

O leitor recebe uma visão de cada bloco descomprimido. A tabela H valida o tamanho do bloco antes de percorrer os fragmentos. No índice I, a busca pelo terminador do nome examina no máximo 65.536 bytes dentro do bloco. O leitor valida os tamanhos dos atributos e dos identificadores de fragmentos antes de consumir cada campo, mesmo quando um filtro dispensa a entrada.

Quando o nome já tem terminador dentro do bloco, a seleção lê diretamente esses bytes. O mapa recebe uma cópia própria apenas ao aceitar o registro. Construir a chave com o comprimento conhecido evita reter a capacidade extra que a libc++ pode reservar ao ampliar uma string vazia. Com `-all`, o prefixo de versão integra o nome antes da seleção.

O comparador de curingas guarda a posição da última estrela e a próxima tentativa para o sufixo. Assim, a profundidade da pilha de execução independe do número de estrelas. Os padrões continuam operando por byte e podem atravessar barras.

`readMetadata` usa `std::expected` para devolver o diagnóstico à função que aplica o registro. A aplicação continua a chamar `libzpaq::error` e a tratar a falha no limite do bloco. Antes de ler as referências, o leitor verifica se a lista inteira cabe no bloco. Para um registro selecionado, `std::views::transform` lê cada identificador little-endian a partir do início da lista e `std::from_range` constrói o vetor definitivo. O vetor pertence à entrada. A visão deixa de ser necessária assim que a construção termina. O cursor avança pelo mesmo número de bytes quando um filtro dispensa o registro.

Um registro completo substitui o anterior, inclusive em caso de exclusão. Enquanto as chaves selecionadas estiverem em ordem crescente ou decrescente, o leitor sugere a posição vizinha para `insert_or_assign`. Ao mudar a direção, deixa a busca a cargo do mapa pelo restante do bloco.

Na adição, uma visão dos bytes ainda disponíveis no buffer de entrada de 4 KiB atravessa os limites dos fragmentos. O fim da entrada só ocorre quando a próxima leitura não produz bytes. Na extração, cada verificação de SHA-1 consome um fragmento da visão do bloco. O tamanho declarado precisa caber nos bytes restantes.

`OutputArchive::write` copia trechos contíguos para o buffer de 64 KiB. Ao preenchê-lo exatamente, mantém os bytes pendentes até a próxima escrita, uma descarga explícita, um reposicionamento ou o fechamento. A destruição após uma falha continua descartando a parte pendente.

O codificador sem modelagem e sem verificação preenche o espaço disponível no quadro atual de 64 KiB por cópia. O primeiro byte que ultrapassar a fronteira passa pelo codificador individual, assim como o fim do segmento. A entrada continua solicitando no máximo 16 KiB por chamada. Um quadro cheio ainda pode ficar pendente quando a leitura termina.

Após carregar o pós-processador, o decodificador escolhe o destino para toda a chamada. Em um bloco sem modelagem, cada lote respeita o fim do quadro, os dados já lidos e o limite pedido. A saída direta também respeita o espaço restante no buffer de destino. Com PCOMP, cada byte passa pelo programa, com o cursor avançado antes de qualquer chamada ao consumidor. O marcador de fim também passa pelo programa antes da descarga. Cabeçalhos, reposição de buffer e fim de segmento mantêm o caminho original de leitura. A descarga continua a escrever antes de atualizar o SHA-1.

Os campos do diário usam ordem de bytes little-endian. SHA e AES leem palavras big-endian. As leituras usam `memcpy` para aceitar endereços desalinhados e `std::byteswap` quando aplicável. O índice de deduplicação continua interpretando o prefixo do hash na ordem nativa, válida apenas em memória.

Em macOS ARM64 com Clang, `arm_features.h` permite ativar AES e SHA-1 separadamente. A primeira chamada verifica o recurso indicado pelo sistema e guarda somente a disponibilidade da instrução. Em caso de falha de detecção, em outras plataformas ou com `-DZPAQ_PORTABLE`, as rotinas portáveis continuam disponíveis. AES utiliza as mesmas chaves de rodada, tamanhos de chave e ordem dos bytes. O modo CTR processa intervalos completos de 16 bytes e verifica os limites de cada byte nas extremidades parciais. O SHA-1 recebe as mesmas 16 palavras já convertidas, em grupos de quatro rodadas. A inicialização, o preenchimento e o formato do resultado são comuns aos dois caminhos.

## Operações e concorrência

- **Adição.** `add` identifica o destino e o índice, valida método e tamanhos, ordena candidatos e coordena a atualização. `Update` reúne os parâmetros e contadores desse trabalho. O empacotamento usa `FragmentIndex` para consultar hashes e enfileira os blocos. Em streaming, os arquivos seguem diretamente para a fila.
- **Confirmação do histórico.** O cabeçalho provisório mantém o tamanho negativo enquanto os dados estão pendentes. Os compressores processam blocos em paralelo. Uma thread de escrita esvazia a fila em ordem. Após o término das threads, a adição escreve as tabelas e o índice e substitui o cabeçalho provisório. Uma atualização sem mudanças pode ser truncada.
- **Extração.** A seleção marca arquivos e fragmentos necessários antes da execução das threads. `ExtractJob` mantém referências ao estado e às opções até a conclusão das threads. Os mutexes separam a reserva de blocos da escrita dos arquivos. A verificação de integridade precede a restauração dos dados de cada bloco. Segmentos de streaming seguem o fluxo sequencial.
- **Índices e reempacotamento.** `repack` concentra cópia integral, criação de índice e seleção de blocos. `journal` compartilha a escrita de cabeçalhos e entradas com a adição. Uma alteração só de metadados pode reutilizar a lista de fragmentos anterior.
- **Listagem.** A operação agrega tamanhos por diretório e calcula as estatísticas de deduplicação sobre o arquivo inteiro. Se o resumo solicitar até um oitavo da lista, a ordenação parcial produz o prefixo com o mesmo comparador. O limite antecede o filtro de tipos de resultado.

### Propriedade e sincronização

Quando há arquivos candidatos, `CompressJob` reserva uma posição por compressor solicitado. Um semáforo conta as posições livres. Cada posição tem um semáforo de entrada e outro para avisar que a saída está pronta. O produtor inicia a thread de escrita ao receber o primeiro bloco e cada trabalhador na primeira utilização da sua posição. O escritor percorre a fila em ordem. Ao alcançar o produtor, transfere os buffers vazios para a próxima posição livre sob o mutex da fila. Assim eles podem ser reutilizados já na próxima entrega. No encerramento, cada posição recebe um marcador vazio. Se ela nunca foi usada, o produtor entrega o marcador diretamente ao escritor. Em caso de exceção, inclusive durante a criação de threads, o proprietário cancela as esperas e aguarda os trabalhadores antes de liberar os buffers.

Sem candidatos, a adição dispensa a fila e o índice de hashes. A escrita do histórico continua responsável por registrar mudanças de atributos, diretórios e exclusões, além de truncar transações vazias.

`Semaphore::wait` verifica o contador e o cancelamento sob o mesmo mutex após cada despertar. O cancelamento libera as esperas sem consumir uma permissão. `ThreadGroup` reúne as threads que a operação precisa aguardar ao sair do escopo.

A seleção conta os blocos indexados distintos que precisam de leitura. O número de leitores fica limitado a esse total e ao valor de `-threads`. A CLI continua mostrando o valor solicitado. A thread chamadora participa do trabalho indexado ou se dedica aos segmentos de streaming selecionados. Se um trabalhador devolver um bloco por falta de memória, a chamadora pode usar o saldo de leitores que deixaram de ser iniciados para novas tentativas após a junção.

Na extração cifrada, `InputKey` pertence à operação. O leitor do índice entrega o contexto AES já preparado. Cada leitor abre seu próprio arquivo, lê novamente o salt completo e confere a identidade do hash de senha nas opções imutáveis. Quando ambos coincidem, copia o contexto para uso local. Caso contrário, executa a derivação normal. A verificação de senha, os parâmetros do Scrypt e o tratamento de salts de índices e de destinos de reempacotamento permanecem independentes.

Cada leitor indexado reutiliza um `StringBuffer`. Quando precisa descomprimir até o último fragmento do primeiro bloco e o bloco tem até 1 MiB, usa o tamanho declarado arredondado para cima a uma potência de dois, com um byte de margem, para dimensionar a primeira alocação. A margem evita o crescimento imediato em uma escrita inicial do tamanho exato. A alocação ocorre na primeira escrita. Para um primeiro bloco maior ou parcial, mantém a capacidade inicial padrão. Em todos os casos, o leitor aplica o limite de saída individual de cada bloco.

`ExtractJob::selectBlock` reserva o trabalho. O mutex de estado também protege o máximo de memória, os contadores e os diagnósticos. A descompressão e a verificação dos hashes ocorrem fora dele. Para a restauração de blocos com pelo menos 64 fragmentos e saída representável em 32 bits, o trabalhador guarda os deslocamentos enquanto verifica os hashes. O uso é de quatro bytes por fragmento até o último solicitado no bloco. Uma falha na alocação opcional mantém a soma direta. O modo `-test` dispensa o cálculo de posições de escrita. O mutex de escrita protege o arquivo aberto e o progresso de cada entrada. Uma escrita contígua bem-sucedida dispensa o próximo reposicionamento. Um intervalo esparso, uma posição desconhecida ou uma escrita parcial exige uma busca explícita. Quando ambos são necessários, a escrita adquire o mutex de estado por um intervalo curto.

`FileHandle` fecha cada arquivo sob sua responsabilidade, inclusive quando uma exceção interrompe o processamento. A extração verifica o fechamento com `reset()` antes de aplicar a data e as permissões POSIX. O leitor, a listagem e o reempacotamento preservam os atributos legados de cinco bytes sem aplicá-los ao sistema de arquivos. A gravação da cauda de `OutputArchive` depende do fechamento explícito. O destrutor libera o arquivo sem confirmar dados pendentes. O objeto AES usa propriedade exclusiva.

No índice, o mapa mantém a ordenação por nome e os iteradores usados pelos blocos. O cálculo dos totais mantém uma pilha de diretórios presentes no mapa. Como os descendentes têm chaves contíguas, cada diretório sai da pilha assim que o prefixo muda. A soma inclui as mesmas entradas da versão anterior, mesmo com diretórios intermediários ausentes. A listagem reserva espaço para as entradas internas visíveis e as externas. O cálculo de tamanhos dos diretórios também conta as entradas vigentes, sem outra passagem pelo mapa.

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
