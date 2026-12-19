#!/usr/bin/env python3
"""Create a measurement inventory and the Portuguese approval tables."""

import argparse
import csv
import itertools
import json
from collections import Counter
from pathlib import Path

import audit_matrix as audit

CORPORA = ("records", "source", "random")
INTERFACES = {"cli": "Aplicação de linha de comando", "lib": "Biblioteca"}
ACTIONS = {"c": "Compressão", "d": "Descompressão"}
OUTCOMES = ("5x", "faster", "open", "slower")
DESCRIBE = {
    "A/D": "Implementação completa frente ao interpretador original",
    "A/B": "JIT com rotinas nativas originais",
    "A/C": "Rotinas otimizadas com o interpretador",
    "C/D": "Efeito adicional do JIT com rotinas otimizadas",
    "B/D": "Efeito adicional das rotinas otimizadas com o JIT",
}


def pt(v, places=3):
    return f"{float(v):.{places}f}".replace(".", ",")


def percent(v):
    return pt(v, 2) + "%"


def factor(value):
    return pt(value) + "×"


def write_csv(folder, name, rows):
    if not rows:
        return
    with (folder / name).open("w", encoding="utf-8", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0]), lineterminator="\n")
        w.writeheader()
        w.writerows(rows)


def speed(cell):
    val = factor(cell["speedup"])
    if cell["status"] == "5x":
        return f"**{val}**"
    if cell["status"] == "slower":
        return f"{val} ↓"
    if cell["status"] == "open":
        return f"{val} ?"
    return val


def report(folders, build, out, diagnostic=False):
    out.mkdir(parents=True, exist_ok=True)
    data = {}
    inventory = []
    summary = []
    validations = []
    meta = {}
    revisions = set()
    for directory in folders:
        checked = audit.collect(directory, build, not diagnostic)
        label = checked["pair"]
        audit.expect(label not in data, "repeated comparison")
        validations.append(checked)
        for letter in label.split("/"):
            descriptor = audit.load(directory / (letter + ".json"))
            audit.expect(
                meta.setdefault(letter, descriptor) == descriptor, (letter, "binary reuse")
            )
            if letter != "A":
                revisions.add(descriptor["revision"])
        cells = audit.table(directory / "summary.csv")
        data[label] = {audit.scenario(r): r for r in cells}
        for r in cells:
            aim = float(r["ms_at_5x"])
            duration = float(r["B_ms"])
            gap = max(0, duration - aim)
            enriched = {
                "reference": label.split("/")[0],
                "candidate": label.split("/")[1],
                **r,
                "excess_ms": round(gap, 8),
                "reduction_needed_pct": round(100 * gap / duration, 7),
            }
            inventory.append(enriched)
    if not diagnostic:
        audit.expect(len(revisions) == 1, ("unmatched revisions", revisions))
        audit.expect(set(data) == set(DESCRIBE), "expected five distinct frozen contrasts")
        windows = sorted((x["start"], x["end"]) for x in validations)
        audit.expect(
            all(prev[1] <= curr[0] for prev, curr in itertools.pairwise(windows)),
            "overlapping comparisons",
        )
        audit.expect(
            all(x["config"] == validations[0]["config"] for x in validations),
            "host, power or test suite changed",
        )
    pairs = [p for p in DESCRIBE if p in data] + [p for p in data if p not in DESCRIBE]
    lines = [
        "# ZPAQ AArch64 · Matrizes de desempenho",
        "",
        "Cada fator divide o tempo da primeira variante pelo da segunda no mesmo par. "
        + "Uma célula corresponde a uma entrada, uma interface, um nível e uma operação. "
        + "A mediana reúne as duas séries úteis. A decisão usa cada série separadamente.",
        "",
        "A é o interpretador original. B liga o JIT. C mantém o interpretador e liga as rotinas "
        + "nativas otimizadas. D liga as duas famílias de mudanças. Cada contraste foi cronometrado "
        + "diretamente. O critério global usa A/D.",
        "",
        "**Negrito** marca 5× confirmado. A seta ↓ indica piora confirmada. Um ponto de "
        + "interrogação indica efeito inconclusivo frente a 1×. Os demais fatores indicam ganho "
        + "confirmado sem satisfazer o critério de 5×. O menor valor é a menor das três medianas. "
        + "A coluna final conta entradas que cumpriram todos os critérios de velocidade.",
        "",
        "| Contraste | 5× | Outros ganhos | Inconclusivos | Pioras | Grupos com 3 de 3 |",
        "|---|---:|---:|---:|---:|---:|",
    ]
    if not build:
        lines[2:2] = [
            "Reconstrução a partir dos manifestos e dados brutos. "
            + "Os executáveis originais não foram reexaminados nesta reconstrução.",
            "",
        ]
    if diagnostic:
        lines[0] = "# Ensaio de geração · dados intermediários sem valor de aceitação"
    tables = []
    decisions = {}
    for key in pairs:
        matrix = data[key]
        counts = Counter(r["status"] for r in matrix.values())
        groups = 0
        title = DESCRIBE.get(key, "Ensaio intermediário")
        tables.extend(["", f"## {key} · {title}", ""])
        for interface, section in INTERFACES.items():
            tables.extend(
                [
                    f"### {section}",
                    "",
                    "| Nível | Operação | Registros | Fontes | Pseudoaleatórios | Menor | Passaram |",
                    "|---:|---|---:|---:|---:|---:|---:|",
                ]
            )
            for level, operation in itertools.product("012345", "cd"):
                trio = [matrix[interface, c, level, operation] for c in CORPORA]
                passes = sum(row["status"] == "5x" for row in trio)
                low = min(float(row["speedup"]) for row in trio)
                groups += passes == 3
                tables.append(
                    "| "
                    + " | ".join(
                        [
                            level,
                            ACTIONS[operation],
                            *map(speed, trio),
                            factor(low),
                            f"{passes}/3",
                        ]
                    )
                    + " |"
                )
                summary.append(
                    dict(
                        contrast=key,
                        scope=interface,
                        level=level,
                        op=operation,
                        **{c: r["speedup"] for c, r in zip(CORPORA, trio, strict=True)},
                        minimum=low,
                        pass_count=passes,
                        meets_5x=passes == 3,
                    )
                )
            tables.append("")
        decisions[key] = {
            "cells": {status: counts[status] for status in OUTCOMES},
            "groups": groups,
            "accepted": groups == 24 and not diagnostic,
        }
        lines.append(
            "| "
            + " | ".join([key, *[str(counts[x]) for x in OUTCOMES], str(groups) + "/24"])
            + " |"
        )
        bad = [(k, r) for k, r in matrix.items() if r["status"] == "slower"]
        if bad:
            tables.extend(
                [
                    "### Pioras confirmadas",
                    "",
                    "| Interface | Entrada | Nível | Operação | Fator | Tempo de referência | Tempo candidato | Diferença de medianas |",
                    "|---|---|---:|---|---:|---:|---:|---:|",
                ]
            )
            for (scope, corpus, level, op), row in bad:
                tables.append(
                    "| "
                    + " | ".join(
                        [
                            scope,
                            corpus,
                            level,
                            ACTIONS[op],
                            factor(row["speedup"]),
                            pt(row["A_ms"]) + " ms",
                            pt(row["B_ms"]) + " ms",
                            pt(float(row["B_ms"]) - float(row["A_ms"])) + " ms",
                        ]
                    )
                    + " |"
                )
        else:
            tables.append("Nenhuma piora confirmada neste contraste.")
    lines += tables + [
        "",
        "## Dados para conferência",
        "",
        "Em [celulas.csv](celulas.csv), os prefixos A e B dos campos de tempo denotam "
        + "respectivamente o primeiro e o segundo lado de cada contraste, indicados por "
        + "\u0060reference\u0060 e \u0060candidate\u0060. A vazão usa MiB de entrada original por segundo. O tempo de "
        + "CPU e o RSS máximo são agregados por mediana. A meta em ms usa um quinto da mediana "
        + "de referência. A diferença de medianas serve ao diagnóstico. O fator publicado é a "
        + "mediana dos quocientes pareados.",
        "",
        "[Grupos por operação](grupos.csv) · [Auditoria independente](auditoria.json) · "
        + "[Decisões e totais](decisoes.json)",
        "",
    ]
    write_csv(out, "celulas.csv", inventory)
    write_csv(out, "grupos.csv", summary)
    (out / "MATRIZES.md").write_text("\n".join(lines), encoding="utf-8")
    (out / "auditoria.json").write_text(
        json.dumps(validations, indent=2, sort_keys=True) + "\n"
    )
    (out / "decisoes.json").write_text(json.dumps(decisions, indent=2, sort_keys=True) + "\n")
    print(json.dumps(decisions, ensure_ascii=False, indent=1))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folders", type=Path, nargs="+")
    evidence = parser.add_mutually_exclusive_group(required=True)
    evidence.add_argument(
        "--build", type=Path, help="Verify the four measured binaries and their manifests"
    )
    evidence.add_argument(
        "--from-archive",
        action="store_true",
        help="Recompute from archived manifests and CSVs without the original release binaries",
    )
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--diagnostic", action="store_true")
    args = parser.parse_args()
    if args.from_archive and any(
        (args.out / file).exists()
        for file in (
            "MATRIZES.md",
            "celulas.csv",
            "grupos.csv",
            "auditoria.json",
            "decisoes.json",
        )
    ):
        parser.error("reconstruct the archived report in a fresh location")
    report(args.folders, args.build, args.out, args.diagnostic)
