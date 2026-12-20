# Como reproduzir

Use o repositório ZPAQ com o histórico da ARM-15, macOS arm64, Clang e Python 3.13. Os manifestos de A, D e E registram compilador, opções, processador e hashes. A árvore E foi criada para medição local, com um índice separado, sobre `6f2bd52453c6af1992793f5c10a64321fdfa2eb6`. O patch no ZIP é relativo a essa base e não inclui os próprios resultados.

## Executar a CLI otimizada

No macOS com Apple Silicon, use `make jit-a64` na raiz do projeto com as opções padrão do alvo. O executável resultante fica em `build/jit-a64/local/j1-n1/zpaq`. A compilação usual de `zpaq` continua disponível. Para os testes, use `make check-jit-a64`, que inclui os observadores AArch64. Os comandos `make check-jit-a64 A64_JIT=1 A64_NATIVE=0` e `make check-jit-a64 A64_JIT=0 A64_NATIVE=1` isolam cada opção. Use `make check` para a compilação padrão. Os experimentos abaixo usam os binários da campanha, cujas opções são registradas nos manifestos.

## Conferir os dados publicados

Extraia `medicoes.zip` em uma pasta vazia. Nessa pasta, o primeiro comando confere a cópia recebida e os demais repetem os cálculos a partir dos pares registrados. Os scripts usam a biblioteca padrão do Python.

```sh
shasum -a 256 -c SHA256SUMS
python3 scripts/analisar.py . arm15/principal.csv
python3 scripts/preservacao.py .
python3 scripts/paired_resources.py DE AE --out resultado
python3 scripts/mesma_entrada.py .
python3 scripts/niveis12.py .
python3 scripts/relatorio.py .
python3 scripts/conclusoes.py resultado
python3 scripts/painel.py resultado
```

Os pares 0 são aquecimento. O auditor aritmético confere o executável, a ordem, os dois tempos, a razão, o ruído de controle e a classificação em cada cenário. As 36 comparações de cada interface são ligadas ao marco publicado pelo tipo de entrada, nível e operação. O script também exige que os hashes de entrada e do arquivo compactado coincidam dentro de cada interface entre o histórico e os novos ensaios.

## Repetir as execuções no Mac

Na raiz de uma cópia de trabalho do repositório, defina `dados` como o caminho absoluto da pasta extraída. Para gerar a árvore de teste original sem alterar o índice ativo ou o branch, use um índice Git temporário. Os comandos seguintes pressupõem o conteúdo atual dos utilitários em `tests/aarch64` desta entrega. O executável A é sempre compilado a partir da revisão fixa do interpretador.

```sh
w=$(mktemp -d)
t=tests/aarch64
base=6f2bd52453c6af1992793f5c10a64321fdfa2eb6
arvore=$(
    export GIT_INDEX_FILE="$w/indice"
    git read-tree "$base" &&
    git apply --cached "$dados/E.patch" &&
    git write-tree
)
test "$arvore" = 6027b9d217c0ca87d13501cb0b1ced3c5a587d16 || exit 1
rev=$(git commit-tree "$arvore" -p "$base" -m 'Local CLI performance snapshot')
python3 "$t/build.py" "$w/bin" A
make jit-a64
python3 "$dados/scripts/verificar_cli.py" "$PWD" "$w/bin/A" "$dados/arm15/principal.csv" "$w/cli-local.csv"
python3 "$t/build.py" "$w/bin" D --revision 13c4269fa14eae72ed962c8817be0385261bddaa
python3 "$t/build.py" "$w/bin" D --revision "$rev" --name E
python3 "$t/build.py" "$w/bin" D --revision "$rev" --name TraceE -D ZPAQ_A64_TRACE
python3 "$t/build.py" "$w/bin" D --revision "$rev" --name Deny -D ZPAQ_A64_DENY
```

Execute uma campanha por vez, com o computador ligado à tomada. O script exige o mesmo compilador e as mesmas condições nas duas variantes. Cada execução gera arquivos novos e verifica o conteúdo restaurado, a data e o modo de acesso. A CLI inclui a criação de um processo novo. A biblioteca usa o relógio do código em memória e pode agrupar operações curtas.

```sh
for ref in D A
do
    python3 "$t/campaign.py" "$w/bin" "$w/${ref}E" --reference "$ref" --candidate E
    python3 "$t/summarize.py" "$w/${ref}E" --main
done

for r in 1 2
do
    python3 "$t/campaign.py" "$w/bin" "$w/P${r}" --scope cli --reference D --candidate E
    python3 "$t/summarize.py" "$w/P${r}"
done

python3 "$t/campaign.py" "$w/bin" "$w/IgualReg" --scope cli --reference A --candidate E --kinds records --nbytes 524288
python3 "$t/campaign.py" "$w/bin" "$w/IgualAle" --scope cli --reference A --candidate E --kinds random --nbytes 262144
python3 "$t/summarize.py" "$w/IgualReg"
python3 "$t/summarize.py" "$w/IgualAle"
python3 "$dados/scripts/analisar.py" "$w" "$dados/arm15/principal.csv"
python3 "$dados/scripts/preservacao.py" "$w"
python3 "$dados/scripts/mesma_entrada.py" "$w"
python3 "$dados/scripts/paired_resources.py" "$w/DE" "$w/AE" --out "$w/resultado"
python3 "$dados/scripts/partida.py" "$w/bin" "$w/resultado"
python3 "$dados/scripts/rotas.py" "$PWD" "$w/bin" "$dados/arm15/principal.csv" "$w/resultado"
python3 "$dados/scripts/cli_diferencial.py" "$w/bin" "$w/diferencial"
```

Para repetir os controles dos níveis 1 e 2 e os ensaios funcionais com os binários recém-compilados, execute os comandos a seguir. A referência `V14Stream` identifica a ARM-14.12.

```sh
python3 "$t/build.py" "$w/bin" D --revision cb36d6ba7295213abfba178634d6e833f3b71d59 --name V13
python3 "$t/build.py" "$w/bin" D --revision d5c3d23c48b0e97000cd8727028d43c60eb2668f --name V14Stream
mkdir -p "$w/validacao/E"
python3 "$t/partial_regression.py" "$w/bin" "$w/validacao/E/partial" --candidate E --trace TraceE --indexed
python3 "$t/campaign.py" "$w/bin" "$w/Curto" --scope cli --reference D --candidate E --levels 1 2 --ops d --nbytes 131072 --kinds records
python3 "$t/campaign.py" "$w/bin" "$w/Mixto" --scope cli --reference D --candidate E --levels 1 2 --ops d --nbytes 4194304 --kinds mixed
python3 "$t/summarize.py" "$w/Curto"
python3 "$t/summarize.py" "$w/Mixto"
python3 "$dados/scripts/niveis12.py" "$w"
python3 "$t/wire.py" "$w/bin" "$w/wire" E
python3 "$t/wire.py" "$w/bin" "$w/wire-deny" Deny
python3 "$t/lz.py" "$w/bin" "$w/lz" E --steps --extended --prefixes
python3 "$t/faults.py" "$w/bin" "$w/fault" E
python3 "$t/workloads.py" "$w/bin" "$w/workloads" E
```

Os diagnósticos com `TraceE` ficam fora das campanhas de tempo. Consulte também `tests/aarch64/README.md` para reproduzir o controle dos níveis 1 e 2 com as revisões anteriores e para executar as suítes de compatibilidade.

## Repetição da descompressão de código-fonte no nível 5

Este ensaio foi selecionado após observar a diferença entre os fatores acumulados no nível 5. As conclusões da matriz principal permanecem inalteradas.

```sh
python3 "$t/campaign.py" "$w/bin" "$w/Fonte5d" --reference A --candidate E --kinds source --levels 5 --ops d
python3 "$t/summarize.py" "$w/Fonte5d"
```

## Comparação direta da CLI com os tamanhos da biblioteca

Para acrescentar os 24 casos de tamanho alterado à comparação direta D/E, execute os seguintes comandos depois de concluir as matrizes principais.

```sh
python3 "$t/campaign.py" "$w/bin" "$w/DiretoReg" --scope cli --reference D --candidate E --kinds records --nbytes 524288
python3 "$t/campaign.py" "$w/bin" "$w/DiretoAle" --scope cli --reference D --candidate E --kinds random --nbytes 262144
python3 "$t/summarize.py" "$w/DiretoReg"
python3 "$t/summarize.py" "$w/DiretoAle"
python3 "$dados/scripts/mesma_entrada.py" "$w"
```
