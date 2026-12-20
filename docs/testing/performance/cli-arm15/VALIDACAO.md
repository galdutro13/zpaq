# Alterações e verificação da CLI AArch64

## O que mudou

- Na criação do arquivo, a CLI passou a ler uma janela de até 256 KiB por chamada e a reutilizar os bytes do fragmento até terminar a classificação, a deduplicação e a cópia para o bloco. O hash de corte permanece na última posição do vetor NEON entre grupos de quatro bytes. Se o grupo puder conter um corte, a rotina escalar refaz a decisão na ordem original.
- Na busca LZ de nível 1, as posições cobertas por uma correspondência entram em grupo na tabela quando existe antecipação suficiente. A variante de seis bytes percorre diretamente a linha quando as oito etiquetas coincidem. A ordem de desempate é a mesma. Para entradas de índice de até 1.024 bytes no formato elegível, uma tabela compacta preserva os endereços lógicos e ocupa menos memória. As mesmas rotinas atendem chamadas equivalentes da biblioteca.
- No primeiro bloco grande elegível, a thread de gravação que aguardava a primeira saída pode executar as verificações normais do sistema e reservar a área do JIT enquanto a compressão prepara os dados. A seleção do modelo, as permissões para execução e a quantidade de trabalhadores permanecem as mesmas.
- Na extração de blocos indexados completos sem senha, o decodificador reconhece a assinatura exata do programa LZ e usa o próprio destino como dicionário. O limite é 16 MiB, sem volta na janela. Uma tentativa inválida restaura a posição do arquivo quando necessário e entrega a leitura ao decodificador habitual. São conferidos os comprimentos dos quadros, distâncias, tamanho de saída, fim do fluxo e bits finais. A verificação de cada fragmento continua antes da gravação.
- Para a BWT compatível, o codec aritmético original ainda consome todos os símbolos. No fim do segmento, a inversão reutiliza a memória da máquina virtual. Para entradas de pelo menos 512 KiB pode recuperar dois bytes por acesso dependente, com uma tabela temporária de 256 KiB. A via convencional permanece disponível se a coluna for inconsistente.
- As especializações da CLI são controladas pelas opções AArch64 do projeto. A compilação padrão e a política do JIT x86 permanecem inalteradas. O formato dos arquivos, a API de leitura incremental e o número de threads da medição foram preservados. Os ganhos medidos incluem as rotinas nativas em C++.

As tentativas de transferir diretamente blocos de saída e de acelerar a passagem de dados armazenados foram retiradas depois de comparações inconclusivas. Antecipar também o laço inteiro de leitura da BWT não trouxe ganho confirmado nos quatro contrastes e ficou fora da versão final. A tabela compacta do índice permaneceu pela redução de memória. No ensaio isolado, quatro dos seis casos reduziram o pico de memória e o ganho de tempo ficou inconclusivo.

## Referências de execução

O arquivo `resultado/imagens.json` no pacote de medições registra os manifestos e a conferência das recompilações. A CLI e o executável de medição da biblioteca da ARM-15 têm os mesmos hashes dos executáveis compilados a partir da árvore de `6f2bd52`. A recompilação do interpretador usada nos testes também reproduziu os dois executáveis históricos. Em ambos os pares, os arquivos estáticos `libzpaq.a` diferiram nos metadados do contêiner, mas cada um dos 15 membros, incluindo o índice, teve o mesmo conteúdo. As comparações de tempo usam os executáveis históricos.

A CLI gerada por `make jit-a64` também passou pelas 18 compressões e 18 extrações da matriz principal. Todos os arquivos comprimidos reproduziram os hashes da ARM-15 e todas as extrações conferiram. A conferência está em `resultado/cli-local.csv` no pacote. As 12 seções com conteúdo em disco do executável local e do executável E da campanha eram idênticas. Os 48 bytes diferentes ficaram no UUID e na assinatura do Mach-O. Por isso, os hashes dos arquivos executáveis completos são diferentes.

## Compatibilidade e estabilidade

| Verificação | Resultado |
|---|---|
| Compilação padrão, apenas JIT AArch64, apenas rotinas nativas e JIT com rotinas nativas | Suítes de compatibilidade, contratos, API e regressão aprovadas |
| AddressSanitizer, UndefinedBehaviorSanitizer e ThreadSanitizer | Suítes e observadores aprovados |
| Leitura cruzada com o interpretador | 74 pares de arquivos idênticos na biblioteca e na CLI, níveis 0 a 5 |
| JIT bloqueado por configuração de teste | Os mesmos 74 pares coincidiram com a referência |
| Atualização, listagem e extração | 14 cargas com 1, 4 e 8 threads, 126 comparações de versões idênticas |
| Decisões LZ | 559 casos e 38.097.342 buscas comparadas |
| Índice compacto | 524.800 endereços conferidos |
| Corte e leitura dos fragmentos | 230.496 estados e 8.644 cortes antecipados, 9.066 fragmentos em 108 arquivos |
| Extração indexada | 262 comparações, 66 leituras LZ diretas, 37 reposicionamentos e 661 colunas BWT |
| Falhas simuladas | Sete casos com mensagens, novas tentativas e arquivos concordantes |
| Leitura por partes, seleção de arquivo, senha, fluxo e danos | 16 situações e 48 execuções com D, E e a versão instrumentada. O conteúdo corrompido foi rejeitado inclusive quando o caminho LZ direto conseguiu produzir bytes |

O primeiro teste adicional de seleção colocou o nome de destino como se fosse um diretório. A própria referência D o interpretou como nome de arquivo quando havia só uma seleção. O verificador foi corrigido para refletir esse comportamento e as 48 execuções foram repetidas. O registro de validação inclui a primeira tentativa.

A compilação de diagnóstico foi executada fora das tomadas de tempo. A [tabela de rotas](rotas.csv) registra as escolhas efetivas. As vias diretas LZ foram observadas nos níveis 1 e 2 de registros e código-fonte. A inversão BWT foi usada nos níveis 3 e 4 de registros e no nível 3 de código-fonte. Os dados pseudoaleatórios selecionaram armazenamento nos níveis 0 a 4.

## Memória e tamanho da CLI

O executável medido cresceu de 967.848 para 985.288 bytes, aumento de 1,80%. A extração direta evita alocar um dicionário separado para os programas LZ elegíveis. Na descompressão dos registros de 1 MiB, a redução mediana do pico residente ficou entre 6,86 e 6,90 MiB nas duas séries dos níveis 1 e 2. O maior aumento entre as medianas por série da CLI foi de 0,422 MiB na compressão dos registros no nível 1.

Entre os seis cenários em que a CLI já liderava, cinco tiveram aumento confirmado de pico residente na comparação direta. O maior desses aumentos foi de 0,359 MiB na compressão dos registros no nível 3. Na compressão do código-fonte no nível 4, o pico caiu nas duas séries. O [relatório de recursos](RECURSOS.md) separa tempo de execução, tempo de CPU e memória.

## Controles para os níveis 1 e 2

A tabela a seguir usa somente descompressão pela CLI, com arquivos e dados selados, uma thread e controles próprios. Todas as comparações tiveram ganho confirmado nas duas séries. Os valores são incrementais sobre a referência indicada em cada linha.

| Entrada | Referência | Nível 1 | Nível 2 |
|---|---|---:|---:|
| Registros de 128 KiB | ARM-13 | 1,779× | 1,788× |
| Registros de 128 KiB | ARM-13, repetição | 1,768× | 1,776× |
| Registros de 128 KiB | V14Stream | 2,226× | 2,188× |
| Registros de 128 KiB | ARM-15 | 1,600× | 1,537× |
| Mistos de 4 MiB | ARM-13 | 2,342× | 2,184× |
| Mistos de 4 MiB | V14Stream | 1,597× | 1,688× |
| Mistos de 4 MiB | ARM-15 | 1,583× | 1,642× |

Os dados detalhados constam de [cli-1-2.csv](cli-1-2.csv). Os identificadores dos executáveis e os registros brutos estão em [medicoes.zip](medicoes.zip).
