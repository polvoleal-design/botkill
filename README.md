# BOTKILL

Motor de xadrez UCI escrito de raiz (C++17, rede NNUE própria) e tabuleiro local para jogar contra ele.
A versão **V18X** empata com o Stormphrax: −0,35 ±9,56 Elo em 1000 jogos a 5+0,05 (V127 E745 D128, 1 fio,
Hash 16, M2). A margem é grande — dizemos empate, não vitória.

*A UCI chess engine written from scratch (C++17, own NNUE net) plus a local board to play it.
V18X ties Stormphrax (−0.35 ±9.56 Elo over 1000 games). Licensed GPL-3.0; see `AVISOS-E-LICENCAS.md`.*

## O que está aqui

| Pasta | O quê |
|---|---|
| `engine/` | o motor (`src/`, `Makefile`), Fathom (Syzygy) e testes |
| `tabuleiro/` | tabuleiro local em Python + HTML, ligado ao motor |
| `tools/` | exportar e permutar a rede (`exportar_xz17k.py`, `permutar_rede_k.py`, `perm715.py`) e medir profundidade |

A **rede** (`V18X.xz17`, 94 MB) e o pacote pronto a usar para macOS estão em **Releases**.
Não está aqui o código de treino: tem caminhos e ensaios antigos por limpar. Fica para uma próxima versão.

## Compilar

```sh
cd engine
make -j8 EXE=bin/botkill        # precisa de clang++ (macOS ou Linux)
```

O motor identifica-se como «BOTKILL V12 experimental» (nome interno da base de código; é a V18X na rede e nas opções).

## Usar com um programa de xadrez (UCI)

```
setoption name EvalFile value /caminho/V18X.xz17
setoption name Hash value 16
setoption name Threads value 1
```
e as opções de `tabuleiro/opcoes/opcoes-V18X.txt` (`eval_mult 150`, o resto afinado).

## Tabuleiro

```sh
python3 -m venv .venv && .venv/bin/pip install chess
.venv/bin/python tabuleiro/tabuleiro.py --engine engine/bin/botkill
```
Põe a rede descarregada de Releases em `tabuleiro/rede/V18X.xz17` (as `opcoes/` já cá estão). O pacote de Releases traz tudo isto montado.
Corre só em `127.0.0.1`. As imagens e vozes do pacote de Releases não estão neste repositório (ver licenças).

## Estado

Pré-visualização. O motor só foi compilado e medido em Mac com chip Apple (arm64). O modo «cine» do tabuleiro
está em desenvolvimento. Contribuições são bem-vindas, em especial: Linux/Windows, WASM (telemóvel), e licenças.

## Licença

Código: **GPL-3.0** (`LICENSE`). Terceiros, dados de treino e activos: **`AVISOS-E-LICENCAS.md`**.
Copyright © 2026 XIZOV.
