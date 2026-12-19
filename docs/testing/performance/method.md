# Como reproduzir as medições de tempo e recursos

O ponto de partida deste ciclo é `53a9dab446d03aaab912a85af325a810d3d852f4`. O alvo é o código C++23 do diretório de trabalho. A versão 7.15 de `9ab539f` é o controle independente de formato, CLI e comportamento.

## Critério de decisão

Uma comparação reúne um controle A/A e duas séries A/B. A sequência começa com BA e alterna a ordem a cada par. O primeiro par de cada cenário aquece os dois processos e fica fora da análise. Os executáveis são compilados antes da medição e os casos rodam sequencialmente. Cada observação de CLI é um processo inteiro. O cronômetro interno dos testes de operações exclui a geração e a verificação dos dados.

Calculamos `100 × (B/A − 1)` por par. Para confirmar uma redução, exigimos que as duas séries apresentem mediana negativa e pelo menos 7 de 8 pares de CLI ou 19 de 21 pares de operação nessa direção. Além disso, a magnitude de cada mediana deve superar a mediana das diferenças absolutas percentuais do controle A/A. A mesma regra vale para aumentos. Os demais resultados são inconclusivos. O quociente das medianas absolutas pode diferir da mediana pareada.

Aceitamos um aumento confirmado de tempo somente quando a pior mediana é de até 3% e a mesma carga reduz CPU ou pico de memória em pelo menos 10% nas duas séries, com confirmação. Avaliamos também as mudanças em valores absolutos, o custo de implementação e os casos de controle. Os percentuais de etapas sucessivas usam bases diferentes. Consulte a comparação acumulada para saber o efeito conjunto.

## Condições

- Os executáveis de produção usam Apple Clang, libc++, C++23, `-O3 -march=native -Dunix -DNOJIT -pthread` e `make -j4`. Usamos o mesmo Mac ARM64 e a mesma fonte de energia em cada comparação. Os metadados guardam os identificadores dos binários, versões, carga, ambiente e hashes dos roteiros. Nas últimas etapas, `SOURCE_DATE_EPOCH` mantém `__DATE__` no mesmo dia das primeiras compilações, inclusive após a meia-noite UTC.
- Fixamos `LC_ALL=C`, `TZ=UTC`, semente 715, conteúdo, nomes, datas de entrada e opções. Os trabalhos de compilação, contagem, cobertura e sanitização rodam separados das medições. A carga do sistema pode variar. Uma mudança de alimentação invalida a comparação afetada.
- `wait4` no macOS fornece CPU do usuário e do sistema e pico de memória residente em bytes. O relatório soma os tempos de CPU e converte o pico para MiB. A vazão usa o tamanho lógico dos dados. Os números de RSS incluem o processo inteiro, bibliotecas, buffers e pilhas.
- O teste rejeita processos com erro, tempo inválido, pares incompletos ou fora de ordem, hashes incompatíveis e mudanças de ambiente dentro da comparação. As saídas determinísticas da compactação devem coincidir byte a byte. A extração cifrada usa uma única entrada por campanha com salt real. Novas campanhas produzem novos salts. A compatibilidade nos dois sentidos é coberta pelos testes de integração.
- A comparação trata saída padrão e de erro separadamente. Aplica a normalização de data de compilação, duração e estimativas da suíte existente. As atualizações de progresso que podem intercalar-se são verificadas na suíte funcional. Para os cenários de streaming sem restauração de data, a data de escrita deve cair na janela da execução, com tolerância de um segundo. Os demais arquivos restaurados mantêm nomes, bytes, modos e datas esperados.
- O custo de memória do índice inclui uma contagem separada das chamadas a `operator new` escalar e dos bytes solicitados. Essa contagem exclui `malloc` e não mede RSS. As contagens de derivações, operações de arquivo e ocupação da fila são diagnósticos em cópias instrumentadas, sem uso no cálculo das diferenças de tempo de produção.

## Cenários direcionados

| Grupo | O que mede |
|---|---|
| `listing` | Os 10, os 1.000 e a metade dos maiores entre 4 mil e 100 mil arquivos, com empates e duplicatas. |
| `cutoff` | Os primeiros 1/16 e 1/8 das entradas e a primeira listagem que exige a ordenação integral, nos dois tamanhos. |
| `directories` | Resumo de 12 mil arquivos em subdiretórios, com e sem filtro que exclui os diretórios. |
| `readers` e `keys` | Extração de 256 KiB com e sem índice e de 8 MiB com vários blocos, com 1 e 8 threads, com e sem senha. |
| `buffers` | Seleção dos primeiros 512 KiB de um bloco de 768 KiB, restauração de um arquivo de 8 MiB num único bloco e um histórico com 64 KiB seguidos de 8 MiB. Usa 1 e 8 threads. |
| `offsets` | Referências sequenciais, inversas, repetidas e embaralhadas a 3 mil, 6 mil e 12 mil fragmentos de 64 bytes. A versão inicial confirma os cortes e a última referência vazia. |
| `writes` e `shared` | 64 arquivos independentes e dois arquivos que reúnem fragmentos de oito transações em ordens diferentes. Verificação e restauração em 1, 3 e 8 threads. |
| `idle`, `queue` e `pressure` | Atualizações sem mudanças, arquivos de 256 KiB, dados repetidos e pseudoaleatórios de 64 MiB, modelagem e streaming em 1, 4 e 8 threads. |
| `parts` | Leitura de uma mesma sequência de bytes dividida em 1, 10 ou 100 partes. A medição isolada também alterna saltos entre partes e dentro da parte atual. |
| `filters` e `index` | Seleção literal e por curingas, índice com rejeição da maioria dos nomes e histórico com diferentes ordens e quantidades de referências. A medição isolada inclui nomes de 16, 26 e 54 bytes. |
| `codec` | Criação e restauração sem modelagem em blocos indexados e de streaming. O teste isolado inclui controles de LZ77, BWT e pós-processamento. |
| `crypto` | Extração de 32 MiB de dados pseudoaleatórios com e sem senha em 1 e 8 threads. As operações isoladas medem SHA-1 por blocos e byte a byte e AES-CTR em posição desalinhada. |
| `transforms` | Restauração com pós-processamento LZ77 e BWT na CLI sobre os mesmos registros. |
| `append` | Atualização de 32 MiB sobre uma cópia da mesma primeira versão, com e sem senha em 1 e 8 threads. A cópia mantém o salt criado pela CLI. O resultado deve ser idêntico byte a byte. |

## Comandos

Use um checkout com os dois commits de referência disponíveis e as dependências normais de compilação e teste. Os exemplos supõem Bash no diretório raiz. Reserve espaço para a compilação, arquivos temporários e saídas. Escolha uma fonte de alimentação estável e execute os comandos em sequência. Os diretórios de medição devem ser novos.

```bash
set -euo pipefail
export LC_ALL=C TZ=UTC PYTHONPATH="$PWD/tests"
export SOURCE_DATE_EPOCH=1797595200
bench=tests/benchmarks
run=$(mktemp -d "${TMPDIR:-/tmp}/zpaq-perf.XXXXXXXX")
mkdir "$run/base"
git archive 53a9dab446d03aaab912a85af325a810d3d852f4 | tar -xf - -C "$run/base"
make -C "$run/base" -j4 CXX=clang++ zpaq
make clean
make -j4 CXX=clang++
make CXX=clang++ check
ZPAQ_CAPTURE=0 ZPAQ_TEST_BINARY="$PWD/zpaq" python3 -m unittest -v compatibility.large_archives
make CXX=clang++ coverage
make CXX=clang++ check-sanitize
make CXX=clang++ check-tsan
make CXX=clang++ coverage-reference
python3 tests/support/extraction_faults.py --reference "$run/base"
python3 tests/support/arm_dispatch.py
git diff --check
```

Os dois últimos programas Python são diagnósticos independentes de `make check`. Eles recompilam módulos em diretórios temporários e os ligam aos demais objetos de produção. O teste de extração injeta `std::bad_alloc` após a reserva de um bloco, impede a alocação da tabela opcional ou combina as duas situações. Confere a retomada, a exaustão das tentativas e os efeitos no disco. Em dois casos adicionais, limita a primeira gravação a um byte e permite ou rejeita o reposicionamento seguinte. Com `--reference`, reproduz essas duas falhas na base e compara a saída normalizada, as permissões, a data e os bytes gravados. A seção sobre as implementações aceleradas descreve o segundo diagnóstico.

Os 44 casos históricos são medidos pelos mesmos programas usados nos ciclos anteriores. Cada invocação de `compare.py` faz sua própria compilação limpa. O controle e as séries devem usar a mesma data de compilação.

```bash
for part in all operations; do
  for series in control 1 2; do
    mode=full
    if [ "$series" = control ]; then mode=control; fi
    python3 "$bench/compare.py" --comparison perf --part "$part" --mode "$mode" \
      --output "$run/$part/$series"
  done
  python3 "$bench/assess.py" "$run/$part"/{control,1,2} > "$run/$part/report.csv"
done
```

Os ensaios direcionados usam as compilações de produção preparadas antes dos testes. Cada invocação de `resources.py` ou `isolated.py` produz o controle, duas séries e um relatório. Os grupos abaixo reproduzem a divisão dos CSVs em `final/`. Para restringir a medição da CLI, acrescente `--cases` seguido dos nomes dos casos. O argumento opcional `--listings` aceita um diretório de arquivos `list-4000.zpaq` e `list-100000.zpaq`. Na ausência desse argumento o próprio roteiro cria as entradas com a mesma semente.

```bash
measure_cli_groups() {
  local label="$1"
  shift
  python3 "$bench/resources.py" --before "$run/base/zpaq" --after ./zpaq \
    --output "$run/$label" --groups "$@"
}
measure_cli_groups list listing directories filters index cutoff
measure_cli_groups parts parts
measure_cli_groups read readers keys crypto append buffers
measure_cli_groups output offsets writes shared
measure_cli_groups codec codec transforms
measure_cli_groups idle idle pressure
measure_cli_groups queue queue
for group in parts filters index codec crypto; do
  python3 "$bench/isolated.py" --before "$run/base" --after . --group "$group" \
    --output "$run/op-$group"
done
for variant in base final; do
  tree=.
  if [ "$variant" = base ]; then tree="$run/base"; fi
  python3 "$bench/diagnostics.py" "$tree" "$run/base/zpaq" \
    readers keys parts shared writes idle pressure queue > "$run/$variant-ops.csv"
done
```

Para auditar os dados guardados, execute `python3 tests/benchmarks/verify_performance.py`. O programa relê os pares do ZIP, testa a consistência das entradas e saídas, recalcula os resumos e compara cada CSV. Nos confrontos finais, verifica também os identificadores dos executáveis e bibliotecas contra [validation.json](validation.json). Uma perda confirmada fora da tolerância em uma etapa mantida faz a verificação falhar. Os CSVs usam ponto decimal. Os campos `A_1`, `B_1`, `A_2` e `B_2` contêm as medianas absolutas em cada série. O campo `confirmed_cost` refere-se ao custo da métrica indicada.

### Implementações aceleradas e portáveis

Em macOS ARM64, o caminho normal exige que o sistema confirme a disponibilidade das instruções. Para comparar com o código portável, use uma árvore de objetos separada e force a opção `ZPAQ_PORTABLE`. O consumidor independente gera as saídas de SHA-1 e AES-CTR antes da operação inversa. O arquivo esperado tem 249.595 bytes e SHA-256 `b1298ae8e5b589b0c5c7710d144d9caff96cf9e7bab7d42ee9c4125d829e7650`.

```bash
clang++ -I"$run/base" -Dunix -DNOJIT -O3 -march=native -std=c++23 \
  tests/contract/library.cpp "$run/base/libzpaq.a" -o "$run/base-contract"
"$run/base-contract" --crypto-trace > "$run/original.bin"
make -j4 CXX=clang++ CPPFLAGS=-DZPAQ_PORTABLE BUILD="$run/portable" \
  LIB="$run/portable/libzpaq.a" BIN="$run/portable/zpaq" check
for binary in build/release/{library,original-header}-contract \
              "$run/portable"/{library,original-header}-contract; do
  "$binary" --crypto-trace > "$run/output.bin"
  cmp "$run/original.bin" "$run/output.bin"
done
shasum -a 256 "$run/original.bin"
```

Em um ambiente de teste separado, `python3 tests/support/arm_dispatch.py` recompila somente os dois módulos de cálculo com uma consulta simulada e os liga ao mesmo consumidor. O teste confere respostas negativas, indisponíveis, de tamanho inadequado e a disponibilidade separada das instruções. O simulador só permite o uso de instruções que a própria máquina informar como disponíveis.

### Repetição de uma etapa

O arquivo [stages.zip](stages.zip) contém as diferenças de produção de cada hipótese, inclusive as descartadas para fins de auditoria. O arquivo `order.json` dentro do ZIP registra o estado pai, a decisão e o SHA-256 de cada diferença. Use apenas os arquivos necessários para a etapa escolhida, sempre em um diretório descartável. A árvore `base` corresponde a `53a9dab`. O [inventário](evidence.json) informa o estado inicial e o final de cada medição.

O campo `cases` do `metadata.json` de cada série identifica as cargas executadas. Para comparar com uma etapa intermediária, restrinja o ensaio a esses mesmos nomes. A matriz inicial de índices tinha 12 casos. As ampliações incluíram primeiro nomes longos e filtrados, chegando a 16, e depois nomes de 26 bytes, totalizando 18. Os grupos `cutoff` e `buffers` também entraram depois da segunda comparação acumulada. O comando `isolated.py --group references` restringe a medição às inserções e substituições em ordem crescente com 1, 64 e 1.024 referências por entrada. O comando completo com `--group index` já inclui esses seis casos. Entre as comparações, os roteiros evoluíram. Dentro de cada confronto, o verificador exige os mesmos hashes dos roteiros nas três séries.

Por exemplo, para reconstruir a primeira hipótese sem tocar no checkout principal, execute os comandos abaixo após preparar `$run/base`. Para uma etapa posterior, aplique os ancestrais na ordem indicada pelo campo `parent` e compile uma cópia de cada estado que vai comparar. Os executáveis, o compilador e o ambiente são registrados no `metadata.json` de cada série. Compilações de outra data podem produzir hashes de executáveis diferentes devido a `__DATE__`.

```bash
mkdir "$run/list"
git archive 53a9dab | tar -xf - -C "$run/list"
unzip -p docs/testing/performance/stages.zip list.patch | (cd "$run/list" && git apply -)
make -C "$run/list" -j4 CXX=clang++ zpaq
python3 "$bench/resources.py" --before "$run/base/zpaq" --after "$run/list/zpaq" \
  --groups listing --output "$run/first-stage"
```
