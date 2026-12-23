# Licenças e avisos — BOTKILL

## A nossa licença

- **Código** (motor em `engine/`, tabuleiro em `tabuleiro/`, ferramentas em `tools/`):
  **GNU General Public License v3.0** — ver `LICENSE`. Copyright © 2026 XIZOV.
- **Rede neuronal V18X** (`V18X.xz17`, distribuída à parte, em Releases): também **GPL-3.0**, no estado
  em que está, sem garantia, e com os avisos abaixo sobre os dados de treino.
- **Imagens, logótipo e vozes** (pacote de descarga do site, pasta `pedra/` e `demo-modo/`): © XIZOV,
  **todos os direitos reservados**. Podem ser usados para correr a app tal como vem; não podem ser
  copiados ou reutilizados noutros projectos. **Não estão neste repositório.**
  O tabuleiro funciona sem elas (as peças têm desenho de reserva).

## Licenças de terceiros

| Componente | Onde | Licença |
|---|---|---|
| **Fathom** (leitura de finais Syzygy, de Ronald de Man, basil00 e Jon Dart) | `engine/externo/fathom/` | MIT — ver `engine/externo/fathom/LICENSE` |
| **python-chess** | instalada à parte pelo arranque (`pip install chess`), não incluída | GPL-3.0 |
| **Dados abertos do Lichess** (puzzles, nomes e linhas de aberturas, frequências do livro) | `tabuleiro/puzzles.json`, `aberturas.json`, `livro_freq.json` | CC0 (domínio público), segundo a origem de onde foram obtidos |

## Dados de treino da rede — leitura obrigatória

A rede V18X foi treinada com:

1. **Dados de treino do Leela Chess Zero**, publicados sob a **Open Database License (ODbL) 1.0**
   (conteúdos individuais sob a DbCL 1.0). *Contains information from the Leela Chess Zero training
   data, made available under the ODbL.* Não redistribuímos esses dados. A ODbL trata uma rede
   treinada com eles como «obra produzida» (exige aviso, não partilha-igual), mas isto é a nossa
   leitura, **não é parecer jurídico**.
2. **Posições avaliadas pelo Stockfish** (motor GPL-3.0). Nenhum código do Stockfish está neste
   repositório. **Não temos parecer sobre o estatuto de uma rede treinada com avaliações de um motor
   GPL.** Por isso a rede segue GPL-3.0, para ficar do lado seguro.
3. **Auto-jogo e dados nossos.**

**Se és titular de direitos sobre algum destes dados e queres falar, escreve-nos** (xizov.com). Se for
preciso, retiramos a rede, sem mexer no código.

## Sem garantia

Software fornecido «como está», sem garantia de qualquer espécie (ver secções 15 e 16 da GPL-3.0).
