# Compressão do próprio ZPAQ

O ensaio adicional compara a especialização de LZ77 com dois pontos de partida. O [primeiro](original.csv) é o código de `53b7731`. O [segundo](invariant.csv) guarda em uma variável booleana local a condição `isa != nullptr` antes do laço. O mesmo programa mediu todos os casos. Apenas `transforms.o` diferiu entre os objetos das três bibliotecas.

| Entrada | Bytes | SHA-256 |
|---|---:|---|
| Cabeçalho público seguido pelos arquivos `.cpp` e `.h` de `src`, em ordem de caminho | 417.729 | `78226abb868c391bd60d2b76bed5fbf32aa608c34a6fcde718649d2f8477cb5d` |
| Executável da referência em 18 de dezembro de 2026 | 425.432 | `65df5686b9ff1d1978cce215ed81ac42475b7ac91ccccc24587802c9f74f29ab` |

São dois níveis, duas buscas e duas entradas. Cada comparação tem um controle e duas séries de 21 pares alternados por cenário, além do primeiro par de aquecimento. Os 1.008 pares medidos estão fora da contagem da campanha principal. Os oito fluxos compactados coincidiram entre as variantes e todas as restaurações reproduziram as respectivas entradas.

Os resultados abaixo usam o [critério da campanha principal](../../README.md#protocolo-de-comparação). A especialização reduziu o tempo de compressão nos quatro casos indicados. Os outros doze resultados, incluindo todas as buscas por vetor de sufixos, foram inconclusivos.

| Comparação com a especialização | Entrada | Busca por hash | Série 1 | Série 2 |
|---|---|---|---:|---:|
| Original | Código-fonte | Nível 1 | -2,71% | -2,94% |
| Original | Executável | Nível 1 | -4,06% | -4,30% |
| Original | Executável | Nível 2 | -5,25% | -5,10% |
| Variável local | Executável | Nível 2 | -3,76% | -4,15% |

## Conferência dos resultados

Os arquivos `metadata.json` registram as linhas de comando, os hashes dos executáveis de medição e as duas entradas. Os arquivos `samples.jsonl` contêm o tamanho e o SHA-256 da entrada, o tamanho e o SHA-256 da saída e a duração em nanossegundos. Os comandos abaixo partem da raiz do repositório.

```sh
dir=docs/testing/metaprogramming/trials/corpus
for group in original invariant
do
  python3 tests/benchmarks/assess.py "$dir/$group-control" "$dir/$group-1" \
    "$dir/$group-2" | cmp - "$dir/$group.csv"
done
```

## Preparação das variantes

Os dois arquivos de diferenças são exclusivos deste ensaio. Aplique [a variável local](invariant.patch) em uma cópia da referência e [a leitura de arquivo](driver.patch) em uma cópia do medidor. A leitura da entrada, a restauração e os resumos ficam fora do tempo de compressão. O executável incorpora a data de compilação em `__DATE__`. Ao repetir em outra data, use o mesmo executável da referência como entrada em todas as variantes e registre seu novo hash.

```sh
set -eu
export LC_ALL=C TZ=UTC
dir="$PWD/docs/testing/metaprogramming/trials/corpus"
work=$(mktemp -d)
mkdir -p "$work/original" "$work/invariant" "$work/candidate" "$work/tests/benchmarks"
git archive 53b7731 Makefile libzpaq.h src third_party | tar -xf - -C "$work/original"
cp -R "$work/original/." "$work/invariant/"
cp tests/benchmarks/operations.cpp "$work/tests/benchmarks/"
(cd "$work/invariant" && patch -s -p1 < "$dir/invariant.patch")
(cd "$work" && patch -s -p1 < "$dir/driver.patch")
make -j4 CXX=clang++ zpaq
make -C "$work/original" -j4 CXX=clang++ zpaq
make -C "$work/invariant" -j4 CXX=clang++ libzpaq.a
cp libzpaq.a "$work/candidate/"
cp "$work/original/zpaq" "$work/binary"
python3 - "$work" <<'PY'
import sys
from pathlib import Path
work = Path(sys.argv[1])
src = work / "original"
files = sorted(p for p in (src / "src").rglob("*") if p.suffix in (".cpp", ".h"))
(work / "source").write_bytes(b"".join(p.read_bytes() for p in [src / "libzpaq.h", *files]))
PY
obj=build/release/src
for variant in original invariant candidate
do
  clang++ -O3 -march=native -std=c++23 -Dunix -DNOJIT -I. -Isrc -pthread \
    "$work/tests/benchmarks/operations.cpp" "$obj"/platform/*.o \
    "$obj"/archive/journal.o "$obj"/archive/io.o "$obj"/archive/selection.o \
    "$work/$variant/libzpaq.a" -o "$work/$variant/operations"
done
(cd "$work" && shasum -a 256 source binary */operations)
```

Para medir um caso, execute os argumentos de `command` registrados nos [metadados](original-1/metadata.json) a partir de `$work`. O exemplo compara o nível 2 com busca por hash sobre o executável. Para repetir a campanha, execute primeiro os dois controles com o mesmo programa dos dois lados. Na primeira série, compare a candidata com a referência e depois com a variável local. Na segunda, inverta a ordem das comparações. Em cada cenário, inicie o aquecimento pela candidata e alterne quem executa primeiro a cada par.

```sh
for variant in original invariant candidate
do
  (cd "$work" && "./$variant/operations" encode x0,2,4,0,3,18 binary)
done
```
