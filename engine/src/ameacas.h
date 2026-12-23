// V16 (06/11/2026): entradas de ameaças da rede XZ16. Réplica exacta de `Threats::map` do treinador
// (bullet/examples/v16/ameacas.rs, desenho do Stormphrax/Viridithas): 2 × 29 904 = 59 808 características,
// sem baldes do rei, com espelho horizontal pelo lado do próprio rei de cada perspectiva.
// As listas são da perspectiva de quem joga (stm) e do outro (ntm), com o tabuleiro relativo a quem joga.
#pragma once
#include "position.h"
#include <vector>

constexpr int AMEACAS_N = 59808;
// V17 (09/11/2026): pares de peões (definição Stormphrax 8.0.0 / Viridithas; réplica de bullet/examples/v17/peoes.rs):
// pares não ordenados de peões em colunas iguais ou vizinhas, 96·95/2 = 4 560 entradas, a seguir às ameaças na mesma
// tabela de colunas (índice AMEACAS_N + par). Só com uma rede XZ17 carregada (PEOES_ON).
constexpr int PEOES_N = 96 * 95 / 2;
constexpr int AMEACAS_TOTAL = AMEACAS_N + PEOES_N;
extern bool PEOES_ON;

void ameacas_init();
// stm/ntm: ameaças e, com PEOES_ON, também os pares (já com o desvio AMEACAS_N)
void ameacas_indices(const Position& pos, std::vector<int>& stm, std::vector<int>& ntm);
// só os pares (0..PEOES_N−1), para a paridade com o treinador
void peoes_indices(const Position& pos, std::vector<int>& stm, std::vector<int>& ntm);
// pares de uma perspectiva com a máscara de casas dessa perspectiva (casa ^ mask), já com o desvio AMEACAS_N; devolve quantos
int peoes_lista(u64 brancos, u64 pretos, int mask, int c, u16* out);

// V16 incremental (07/11/2026). AMEACAS_ON liga o cálculo da variação em make_move (rede com ameaças carregada).
extern bool AMEACAS_ON;
extern const i16* AMEACAS_TW;   // colunas da rede carregada (para pré-carregar no make_move)
extern int AMEACAS_H;
// Lista completa de uma perspectiva (cor absoluta), não ordenada. Igual, como conjunto, à de ameacas_indices.
void ameacas_persp(const Position& pos, Color c, std::vector<int>& out);
// Características locais a um lance: pares com atacante em A ou vítima em S (casas absolutas), nas duas perspectivas.
struct AmeacaLocal { static constexpr int MAX = 128; int n[2]; u16 f[2][MAX]; bool over[2]; };
// Tabuleiro leve (o suficiente para enumerar ameaças): serve para reconstruir o pai a partir do filho e do DirtyPiece.
struct Tab {
    u64 bt[6], bc[2];
    Piece m[64];
    u64 pieces() const { return bc[0] | bc[1]; }
    u64 pieces(Color c) const { return bc[c]; }
    u64 pieces(PieceType pt) const { return bt[pt]; }
    u64 pieces(Color c, PieceType pt) const { return bc[c] & bt[pt]; }
    u64 pieces(PieceType a, PieceType b) const { return bt[a] | bt[b]; }
    Piece piece_on(int sq) const { return m[sq]; }
    int king_sq(Color c) const { return lsb(bc[c] & bt[KING]); }
};
void tab_de(const Position& pos, Tab& t);
void tab_desfaz(Tab& t, const DirtyPiece& d);          // filho -> pai
bool ameacas_rei_muda(const DirtyPiece& d, int c);      // o rei de c mudou de metade (espelho): refazer essa perspectiva
// variação de pai para filho (d.full por rei a mudar de metade ou transbordo); marca d.pronto
void ameacas_delta_tab(const Tab& pai, const Tab& filho, const DirtyPiece& dp, AmeacaDelta& d);
void ameacas_delta(AmeacaLocal& velho, AmeacaLocal& novo, AmeacaDelta& d);
