# Comportamento observado na versão 7.15

A referência é o commit `9ab539f644e364f0d92e2918b90ce2534c75653f`. O [manual](../../zpaq.pod) descreve o uso esperado. Os testes preservam o que o executável e a biblioteca originais produziram no macOS ARM64 com o interpretador ZPAQL.

## Resultados históricos da referência

A [matriz de correções funcionais](../testing/correcoes-funcionais.md) identifica as diferenças intencionais da implementação atual. Entre elas estão a leitura de cabeçalhos divididos, os metadados em streaming, a verificação sem escrita e a comunicação de erros ao chamador.

| Operação | Resultado observado | Evidência |
|---|---|---|
| Executar sem argumentos | Ajuda em stdout, stderr vazio, código 1, sem linha de duração | [help.json](../../tests/fixtures/help.json) |
| Listar um arquivo inexistente | Diagnóstico em stderr, código 2 | [missing.json](../../tests/fixtures/missing.json) |
| Adicionar apenas um caminho inexistente a um arquivo novo | Diagnóstico em stderr, código 0 e remoção do arquivo vazio | [add-missing.json](../../tests/fixtures/add-missing.json) |
| Arquivo cifrado multipartes com salt de 32 bytes seguido de apenas um byte legível na próxima parte | A verificação inicial pede quatro bytes em uma única leitura e retorna `password incorrect`, código 2, mesmo com a senha correta. Com quatro bytes disponíveis, a restauração funciona. | [test_multipart_boundaries](../../tests/regression/test_resources.py) |
| Adicionar sem mudanças a um arquivo local | A transação vazia é truncada e os bytes anteriores permanecem iguais | [unchanged.json](../../tests/fixtures/unchanged.json) |
| Comparar conteúdo alterado, com data, tamanho e permissões iguais | A comparação padrão pode indicar igualdade. A comparação com `-force` lê os dados e indica diferença | [compare.json](../../tests/fixtures/compare.json) |
| Listar streaming | A data de cada entrada é a data da consulta. Usar `-until` com uma data fixa torna o valor reproduzível | `test_cross_read_and_encoding` |
| Extrair com `-test` | Verifica os dados e preserva os arquivos no cenário comum | `test_existing_output_and_test_only` |
| Extrair com `-test -index idx.zpaq` | Cria o índice no disco. O manual descreve ausência de escrita nessa combinação | [test-index.json](../../tests/fixtures/test-index.json) e [index.zpaq](../../tests/fixtures/index.zpaq) |
| Extrair dois blocos com o primeiro danificado | Registra falha do checksum, recupera o arquivo íntegro do outro bloco e retorna 1 | [recovery.json](../../tests/fixtures/recovery.json) |

Esses resultados servem como referência de compatibilidade. Qualquer correção funcional precisa ter seu efeito avaliado separadamente, em especial para automações que dependam dos códigos de saída ou da ausência de escrita.

## Sincronização na versão C++14

O ThreadSanitizer reproduziu a disputa de leitura e gravação de `maxMemory` na extração com três threads da versão modular `519f83c`. A correção protege a comparação e a atualização sob a mesma trava. No relatório de falha, o número de MB passa a refletir o maior custo de bloco observado. O texto, a precisão, o código de saída e a recuperação dos demais arquivos continuam protegidos pelos testes.

No cenário com os métodos `00`, `x0,3ci1` e `10`, o arquivo corrompido é omitido e os outros dois são recuperados. O resultado esperado em `stderr` inclui `5.447 MB` com uma ou três threads e o retorno é 1.

A espera antiga no semáforo POSIX verificava o contador uma única vez. Essa fragilidade foi identificada por inspeção. Na implementação atual, uma thread só obtém uma permissão quando o contador permite. Se o produtor falhar antes de encerrar a fila, o cancelamento acorda as threads sem atribuir trabalho inexistente.

## Contratos da migração para C++23

O cabeçalho público exige C++23. `StringBuffer::view()` oferece acesso aos bytes escritos, inclusive aos zeros internos e aos bytes já lidos. A visão não possui os dados. Obtenha outra após modificar o buffer. Uma posição de escrita além da alocação produz o diagnóstico `StringBuffer view exceeds allocation` ao pedir a visão.

O método personalizado inválido `-mx0,0c6000` gera um tamanho de contexto negativo. A versão 7.15 produz o token `/` ao formatá-lo e informa `Config line 2 at /: expected a number`. A conversão decimal preserva esse diagnóstico. A chamada interna `itos(0, 0)` continua devolvendo uma string vazia.

O leitor ignora menos de nove bytes restantes no fim de um índice. Um registro com data, mas sem nome terminado dentro do bloco, aciona `filename too long`. Uma atualização incompleta mantém o valor anterior no mapa. Os contadores avançam nos mesmos pontos da versão de referência.

## Falhas de escrita na extração indexada

Na revisão `53a9dab`, uma gravação parcial podia retornar sucesso e aplicar a data original a uma cópia incompleta. Na implementação atual, [extraction_faults.py](../../tests/support/extraction_faults.py) induz uma gravação curta e uma falha de reposicionamento em execuções separadas. Ambas devem retornar 1, interromper a gravação do trecho e deixar de aplicar a data do original.

Os [testes de escrita](../../tests/fixes/test_writes.py) também cobrem o fechamento dos arquivos, a saída em streaming, a preservação do histórico e a repetição de uma atualização após falha.

## Matriz de rastreabilidade

Os identificadores correspondem aos testes executáveis. As verificações de saída comparam os canais separadamente. Os testes de arquivos verificam também os efeitos no disco.

| Área e risco | Comportamento protegido | Testes |
|---|---|---|
| [Contrato da CLI](../../tests/contract/test_cli.py) | Ajuda, opções desconhecidas, argumentos e métodos inválidos, nomes de comandos, extensão implícita, destino vazio e códigos de saída | `test_usage`, `test_invalid_parameters`, `test_custom_method_diagnostic`, `test_aliases_and_extension`, `test_missing_and_empty` |
| [Árvores e seleção](../../tests/characterization/test_workflows.py) | Binários, textos, arquivos vazios, espaços, Unicode, diretórios vazios, permissões, datas, links simbólicos ignorados, precedência de exclusões e renomeação | `test_tree_and_selection` |
| [Histórico](../../tests/characterization/test_workflows.py) | Adição, atualização, exclusão, restauração por data e versão positiva ou negativa, todas as versões, truncamento, reutilização dos fragmentos e alteração só de atributos | `test_history`, `test_dedup_comparison_and_force` |
| [Operações especiais](../../tests/characterization/test_workflows.py) | Seleção e cópia integral, índices, arquivos multipartes equivalentes à concatenação, senha ausente ou incorreta e recriptografia | `test_repack_and_index`, `test_multipart`, `test_keys` |
| [Regressões históricas](../../tests/regression/test_archives.py) | Cópia do próprio executável, primeiro segmento sem nome (3627de3), índice criptografado por partes (0fd0499), múltiplos segmentos e formatos incompatíveis | `test_original_smoke`, `test_unnamed_first_segment`, `test_encrypted_remote_parts`, `test_streaming` |
| [Proteção de dados](../../tests/regression/test_archives.py) | Arquivos existentes, sobrescrita explícita, teste sem extração, geração de índice, transação incompleta, truncamento, recuperação parcial e checksum | `test_existing_output_and_test_only`, `test_test_with_index_still_writes`, `test_interrupted_transaction`, `test_corrupt_and_partial_recovery` |
| [Limites e concorrência](../../tests/regression/test_archives.py) | Fronteiras de fragmentos e buffers, vários blocos, saída binária e conteúdo idênticos com uma e três threads | `test_fragment_limits`, `test_blocks_and_threads` |
| [Compatibilidade multibloco adicional](../../tests/compatibility/large_archives.py) | Leitura cruzada com a versão 7.15, dois a quatro trabalhadores na candidata, arquivos vazios, binários, fragmentos compartilhados, streaming e cifra | `test_parallel_cross_reads` |
| [Extração paralela](../../tests/regression/test_concurrency.py) | Pico de memória em recuperação parcial, fila com mais blocos que posições, fragmentos compartilhados e encerramento | `test_parallel_recovery_reports_peak`, `test_queue_wrap_and_shutdown` |
| [Índice](../../tests/regression/test_index.py) | Chaves longas, troca de vetores, exclusão e restauração de entradas de versões diferentes | `test_replace_delete_and_restore_long_keys` |
| [Interoperabilidade](../../tests/compatibility/test_interop.py) | Métodos 0 a 5, BWT explícita e streaming, quatro combinações de escritor e leitor, dois sentidos de atualização incremental, com e sem senha, percentuais de progresso e retornos de carro | `test_cross_read_and_encoding`, `test_alternating_updates`, `test_progress` |
| [Fragmentação](../../tests/compatibility/test_interop.py) | Mesmos bytes com a versão 7.15 em limites de preenchimento do SHA-1, buffers e fragmentos. Leitura cruzada e conteúdo duplicado | `test_fragment_and_digest_boundaries` |
| [Renomeação no histórico](../../tests/compatibility/test_interop.py) | A opção `-to` produz índices decrescentes e fora de ordem. Escritores alternados produzem os mesmos bytes e a extração com `-all` preserva nomes, datas e modos | `test_renamed_history` |
| [Biblioteca](../../tests/contract/library.cpp) | Transportes padrão, EOF, leituras parciais, visão dos bytes escritos, limites de memória, alinhamento, callback de erro, SHA-1 e AES-CTR com entradas desalinhadas, SHA-256, Scrypt e derivação de chave | `buffers`, `bufferView`, `crypto` |
| [Interpretador](../../tests/contract/library.cpp) | Equivalência entre execução completa e passo a passo, avanço de uma instrução, saída e parada em `HALT` | `ZPAQL::step`, `execute`, `language` |
| [Formato e interpretação](../../tests/contract/library.cpp) | Segmentos, cabeçalhos, comentários, checksums, hook externo de estatísticas, leitura parcial, LZ77, BWT, E8E9, operandos ZPAQL, saltos e erros de compilação e execução | `segments`, `methods`, `language` |
| [Fronteiras internas](../../tests/contract/archive.cpp) | Valores iniciais, filtros, arquivos multipartes, conversão de datas, colisões, acesso desalinhado, registros truncados e fora de ordem, posição de leitura e bytes do cabeçalho C | `defaults`, `selection`, `fragments`, `indexRecords`, `journal` |
| [Conversões e escrita](../../tests/contract/archive.cpp) | Limites inteiros, zeros à esquerda, contagem de bits, escrita em blocos, reposicionamento e descarte do último buffer | `numbers`, `bufferedOutput` |
| [Recursos e filas](../../tests/contract/archive.cpp) | Despertar sem permissão, cancelamento, contagem de permissões, interrupção do produtor, fechamento e transferência de descritores | `spuriousWakeup`, `permits`, `interruptedProducer`, `ownership` |
| [Pós-processamento](../../tests/contract/library.cpp) | Estados numéricos, saída direta, programa PCOMP, erros de carregamento e retomada de leituras parciais nas 19 configurações | `postProcessor`, `methods` |
| [Armazenamento](../../tests/contract/library.cpp) | Alinhamento de 64 bytes, redimensionamento, inicialização e falha por tamanho excessivo em quatro larguras de elemento | `alignedStorage` |
| [Listagem completa](../../tests/compatibility/test_interop.py) | Saídas padrão e de erro nas fronteiras de `-summary`, incluindo seleção e filtros de apresentação, comparadas com a versão 7.15 | `test_summary_output` |
| [Resumo e diretórios](../../tests/regression/test_resources.py) | Prefixo da ordem total em empates, duplicatas, filtros, subdiretórios e versões removidas | `test_summary_prefix`, `test_nested_sizes` |
| [Escolha de leitores](../../tests/regression/test_resources.py) | Seleção vazia, um e vários blocos, streaming, arquivos mistos, contagem anunciada e uso da senha | `test_selected_block_readers`, `test_reader_key_scope` |
| [Escrita da restauração](../../tests/regression/test_resources.py) | Ordem direta, inversa, compartilhamento, fragmentos repetidos, lacunas, verificação, colisões e erros de abertura | `test_fragment_order_and_holes`, `test_write_collisions_and_failed_open` |
| [Atualizações](../../tests/regression/test_resources.py) | Histórico sem dados novos, alteração de atributos, diretórios, exclusões e arquivos de conteúdo duplicado | `test_queue_without_new_data` |
| [Partes e filtros](../../tests/regression/test_resources.py) | Salts, partes vazias, limites de leitura, caminhos UTF-8 e padrões sobrepostos | `test_multipart_boundaries`, `test_wildcard_selection` |
| [Fronteiras do arquivamento](../../tests/contract/archive.cpp) | Encerramento com posições sem uso, troca do salt ou da senha, deslocamentos absolutos e equivalência com o comparador recursivo | `queueLengths`, `readerKeys`, `partBoundaries`, `wildcardMatrix` |
| [Blocos sem modelagem e cifras](../../tests/contract/library.cpp) | Limites de 16 e 64 KiB, chamadas de escrita, erro durante a transferência, fim de entrada, SHA-1 e operação AES-CTR desalinhada | `unmodeledFrames`, `codecCallbacks`, `cryptoSlices` |

O caso `a+= 128` inclui o byte superior do resultado. Isso documenta o valor esperado pelo interpretador para o defeito histórico do commit 9ab539f. A verificação da montagem x86 permanece fora do ambiente testado.
