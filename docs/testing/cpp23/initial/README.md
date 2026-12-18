# Medições anteriores ao ajuste da extração e da leitura do índice

A primeira candidata tinha a impressão digital de fontes `3d6f7570418365e07a24d8b24e4aaba24de078832a44651227ba1ac8c740ae6c`. A campanha usou dois controles e duas séries de cada comparação em 13 cenários da CLI e seis de índice, com 1.840 pares medidos. A [comparação B/C](code.csv) motivou a investigação da extração com método `10`. Os [resultados A/B](standard.csv) isolam o padrão e os [resultados A/C](total.csv) medem a migração nessa etapa.

Os arquivos brutos e os metadados foram preservados como registro da decisão. Para conferir os cálculos dessa versão, execute `python3 tests/benchmarks/campaign.py --verify docs/testing/cpp23/initial` na raiz do repositório. O [relatório da candidata final](../README.md) reúne as medições posteriores, com o laço do interpretador revisado e mais seis cenários do índice.
