# Testes e validação do ZPAQ

O [relatório da CLI AArch64](performance/cli-arm15/README.md) compara a versão otimizada com a [ARM-15](performance/arm15/README.md) e o interpretador original. O [painel por nível e operação](performance/cli-arm15/painel.html) separa os ganhos incrementais, os fatores acumulados e as seis situações em que a CLI já superava o fator da biblioteca. Para compilar e testar no macOS com Apple Silicon, use `make jit-a64` e `make check-jit-a64`.

O [relatório de desempenho e consumo de recursos](performance/README.md) usa `53a9dab` como referência. O [protocolo](performance/method.md) descreve os casos dirigidos, os controles de variação, os testes de compatibilidade e a reprodução dos relatórios a partir dos pares medidos.

O [relatório de metaprogramação](metaprogramming/README.md) compara a implementação com `53b7731`, em C++23 nas duas variantes. Inclui o custo de compilação, o tamanho dos binários, a equivalência das tabelas e os ensaios descartados.

O [relatório de migração para C++23](cpp23/README.md) compara a candidata com `855cd22` em C++14 e C++23. O [relatório anterior](cpp14/README.md) usa a versão modular `519f83c`. A referência da CLI e do formato continua sendo `9ab539f644e364f0d92e2918b90ce2534c75653f`. A validação usou macOS ARM64, Apple Clang 21.0.0, GNU Make 3.81 e Python 3.13.13, com `-Dunix -DNOJIT`. Os comandos partem da raiz do repositório.

## Reprodução

| Comando | Resultado |
|---|---|
| `make clean && make -j4` | Compila o executável, a biblioteca estática e o manual. A limpeza remove somente produtos de compilação e teste conhecidos |
| `make check` | Executa as suítes funcionais, os contratos e a compatibilidade. A primeira comparação reconstrói a referência usando o Git local |
| `make check-characterization` | Seis testes de fluxos completos e referências estáveis |
| `make check-regression` | 22 testes de regressões históricas, falhas, índices, limites, concorrência e uso de recursos |
| `make check-fixes` | [Correções funcionais](correcoes-funcionais.md) com testes de histórico, restauração, seleção, escrita, concorrência, opções e compilação |
| `make check-contract` | Cinco testes da CLI e dois executáveis C++ de contrato, um consumidor público e outro de interfaces internas |
| `make check-api` | Confere a rejeição de C++20 pelo cabeçalho atual e executa o consumidor C++23 com o cabeçalho de `9ab539f` ligado à nova biblioteca |
| `make check-compat` | Seis testes diferenciais, incluindo listagens completas, leitura cruzada, limites de fragmentação, renomeação fora de ordem e atualização alternada |
| `make coverage-reference` | Executa o teste legado isoladamente e depois toda a suíte aplicável ao código original, incluindo o consumidor público |
| `make coverage` | Reconstrói o perfil instrumentado do código modular, executa a suíte e verifica os pisos de linhas e ramos |
| `make check-sanitize` | Roda a mesma suíte com AddressSanitizer e UndefinedBehaviorSanitizer, interrompendo a execução que detectar um erro |
| `make check-tsan` | Executa a suíte em uma compilação separada com ThreadSanitizer, incluindo cancelamento e extração com várias threads |
| `make benchmark` | Compara o executável e o leitor de índices com `855cd22` em macOS. Grava amostras e resumos em `build/bench` |
| `make benchmark BENCH_ARGS="--comparison meta --mode full"` | Compara a árvore de trabalho com `53b7731`. Acrescente `--part operations` para medir a escrita do índice, os modelos e as transformações isoladamente |
| `make benchmark-matrix` | Executa os dois controles e duas séries por comparação, verifica a equivalência das condições e gera os três relatórios da migração |

Os testes usam a biblioteca padrão de Python 3.9 ou posterior. O código de produção, os testes internos e os dois consumidores públicos usam C++23. As referências históricas exigem que os objetos do Git estejam presentes localmente. A instrumentação usa Clang, `llvm-cov` e `llvm-profdata`, acessíveis pelo PATH ou por `xcrun`. A geração do manual requer `pod2man`. Ao trocar de compilador ou opções, executar `make clean`. As medições em `build/bench` são preservadas.

Cada cenário da CLI usa um diretório temporário próprio, sem expansão por shell, e limita cada processo a 90 segundos. A suíte usa senhas de teste. A configuração de referência faz uma extração local dos fontes, sem checkout da árvore de trabalho e sem download. Os [arquivos de referência](../../tests/fixtures/README.md) ficam separados dos resultados gerados. Nenhum alvo do Makefile os atualiza.

A medição atual contabiliza os cabeçalhos de `src/common` uma vez, em um grupo próprio sujeito aos mesmos pisos da aplicação e da biblioteca. A [matriz de desempenho](cpp23/README.md) apresenta separadamente o efeito do padrão C++, das mudanças de implementação e da migração completa.

## Cobertura da refatoração modular anterior

Os valores de cada célula são percentuais de **linhas / ramos**. A primeira coluna reproduz o teste antigo com a mesma forma de contagem usada nas demais medições.

| Código | [Teste legado](smoke.json) | [Antes de mover os fontes](original.json) | [Suíte final sobre 7.15](reference.json) | [Modular](final.json) |
|---|---:|---:|---:|---:|
| CLI, plataforma e arquivamento | 55,48 / 36,39 | 91,98 / 78,56 | 91,98 / 78,56 | **93,13 / 79,46** |
| Biblioteca e cabeçalho público | 38,68 / 40,67 | 92,25 / 82,34 | 92,50 / 82,39 | **92,47 / 82,31** |
| divsufsort | 0,08 / 0,19 | 58,36 / 47,11 | 58,36 / 47,11 | 58,33 / 47,01 |

A avaliação preliminar com `llvm-cov report` sobre o teste antigo havia registrado 38,00% das linhas e 32,25% dos ramos no agregado, incluindo a dependência de terceiros. A tabela usa registros LCOV por área. O total de linhas e ramos pode variar entre compilações por causa da instanciação de métodos inline, das expansões de macros e da reorganização dos fontes. O teste legado também compacta o próprio executável, cujo conteúdo varia com a compilação.

Os pisos obrigatórios são **80% de linhas e 65% de ramos em cada área própria**. Na primeira medição completa, ambos foram atingidos antes da decomposição. A versão final cobriu 2.291 de 2.460 linhas e 1.346 de 1.694 ramos da aplicação, além de 3.009 de 3.254 linhas e 1.684 de 2.046 ramos da biblioteca. Foram exercitadas 111 de 112 funções da aplicação e 197 de 198 da biblioteca. As duas funções sem execução foram `OutputFile::put` e `LZBuffer::get`. Os caminhos testados usam operações em bloco.

### Como interpretar os relatórios

O [gerador](../../tests/support/report.py) agrupa perfis de cada executável separadamente e faz a união por localização de linha, identificação de ramo ou nome de função no arquivo. Isso evita somar novamente código exercitado tanto pela CLI quanto pelos consumidores. Os perfis de teste usam `-O0 -g`. A comparação funcional também roda com a configuração de distribuição `-O3 -march=native`.

O cálculo inclui os cabeçalhos próprios e os ramos sem execução. Fontes dos testes e cabeçalhos do sistema ficam fora do produto medido. A dependência de terceiros é identificada pelo intervalo 4658–6435 do arquivo original ou pelo diretório dedicado na versão modular. Ela tem métricas próprias. As condicionais excluídas pelo pré-processador não integram o código compilado.

Os resultados locais ficam em `build/coverage`, `build/coverage-reference` e `build/coverage-smoke`. Cada diretório contém um resumo JSON, os registros LCOV em `coverage.info`, um inventário combinado em `uncovered.txt` e páginas HTML por executável em `html`. Os quatro JSON desta pasta são registros da execução observada, mantidos separadamente das novas medições.

## Evidências e limites da versão 519f83c

- Os 23 testes Python e os dois programas C++ passaram no código modular, inclusive nas execuções instrumentadas. A versão original passou nos 23 testes e no consumidor público. O consumidor interno verifica as novas fronteiras e só se aplica à versão modular.
- A [matriz de comportamentos](../behavior/README.md) associa cada cenário crítico e contrato especificado à sua verificação. Não houve divergência pendente na comparação após fixar a data de consulta do streaming. O teste de progresso mantém percentuais, ordem e retornos de carro e normaliza apenas o tempo estimado.
- As etapas de plataforma e CLI, estado e leitura, operações e biblioteca passaram pela suíte, pelos pisos de cobertura e pelos sanitizadores. Nenhuma ocorrência de ASan ou UBSan apareceu nos cenários executados, na referência ou no produto final.
- Um consumidor compilado com o cabeçalho de 9ab539f foi ligado à nova biblioteca e executado com sucesso. O teste cobre compatibilidade de uso da API neste ambiente. A única diferença em `libzpaq.h` é uma linha de documentação.
- Uma instalação de teste com `DESTDIR` temporário confirmou os bytes e os modos 0755 do executável e 0644 do manual. O corpo de divsufsort e seu aviso de licença foram conferidos byte a byte com o trecho de 9ab539f.
- Uma compilação adicional com `-Wall -Wextra` reencontrou o aviso de subtração de ponteiro nulo no cálculo de alinhamento em `libzpaq.h` e parâmetros não usados. Esses avisos também ocorrem no código original. O cálculo foi preservado.
- Windows, Linux e execução JIT x86 permanecem sem validação de execução. Os testes concorrentes verificam resultados e término nos cenários especificados. Não esgotam todos os escalonamentos possíveis.
