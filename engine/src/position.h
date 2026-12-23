// BOTKILL V9 — posição. Fazer/desfazer com pilha de estados; cada estado guarda o que mudou
// (DirtyPiece) para a rede actualizar o acumulador de forma incremental.
#pragma once
#include "bitboard.h"
#include <string>

struct DirtyPiece {
    int n = 0;                 // 1 a 3 peças mexidas
    Piece pc[3];
    int from[3], to[3];        // casa 64 = sai/entra do tabuleiro
};

// V16 (07/11/2026): variação das características de ameaça causada pelo lance que levou a este nível, por perspectiva
// (cor absoluta). f guarda [somar de 0 | subtrair de 0 | somar de 1 | subtrair de 1] por esta ordem; full[c] = refazer do zero.
struct AmeacaDelta {
    static constexpr int MAX = 96;   // V17: 56 -> 96 (pares de peões)
    u16 f[MAX];
    u8 na[2], ns[2];
    bool full[2];
    bool pronto;   // calculada (preguiçosa: só quando uma avaliação a pede)
};

struct StateInfo {
    u64 key, pawn_key, nonpawn_key[2];
    int castling, ep, rule50, plies_from_null;
    Piece captured;
    u64 checkers;              // peças que dão xeque ao rei de quem joga
    u64 blockers[2];           // peças (de ambas as cores) que tapam um ataque ao rei da cor c
    u64 pinners[2];            // deslizantes da cor ~c que cravam contra o rei de c
    DirtyPiece dirty;
};

namespace Zobrist {
extern u64 psq[12][64], castling[16], ep[8], side;
}

// Vista pequena, privada de cada Position (logo de cada Worker). Não ocupa a
// pilha de estados. Cores absolutas: o lance nulo não invalida estes ataques.
struct PositionViews {
    u64 attacks[2] = {};
    unsigned valid = 0;
    void invalidate() { valid = 0; }
};

class Position {
public:
    static void init();
    bool set_fen(const std::string& fen);
    std::string fen() const;

    Piece piece_on(int sq) const { return board[sq]; }
    u64 pieces() const { return by_color[0] | by_color[1]; }
    u64 pieces(Color c) const { return by_color[c]; }
    u64 pieces(PieceType pt) const { return by_type[pt]; }
    u64 pieces(Color c, PieceType pt) const { return by_color[c] & by_type[pt]; }
    u64 pieces(PieceType a, PieceType b) const { return by_type[a] | by_type[b]; }
    int king_sq(Color c) const { return lsb(pieces(c, KING)); }
    Color side_to_move() const { return stm; }
    const StateInfo& state() const { return states[sp]; }
    const StateInfo& state_at(int back) const { return states[sp - back]; }
    const StateInfo& state_index(int k) const { return states[k]; }
    u64 key() const { return states[sp].key; }
    u64 checkers() const { return states[sp].checkers; }
    bool in_check() const { return states[sp].checkers != 0; }
    int game_ply() const { return ply; }
    int stack_size() const { return sp; }
    AmeacaDelta& threat_delta(int k) const { return tds[k]; }
    const Piece* mailbox() const { return board; }

    u64 attackers_to(int sq, u64 occ) const;
    bool attacked_by(Color c, int sq, u64 occ) const;
    u64 attacks_by(Color c) const;     // ocupação actual, inclui rei e peças cravadas
    bool is_legal(Move m) const;        // para lances pseudo-legais desta posição
    bool is_pseudo_legal(Move m) const; // para lances vindos da TT / killers
    bool is_pseudo_legal_ref(Move m) const; // referência lenta (geração completa), só para testes
    bool gives_check(Move m) const;     // referência: consulta deslizantes por lance (lances especiais e testes)
    // Casas de xeque por tipo de peça e peças que descobrem xeque, calculadas uma vez por nó (método Stockfish).
    struct CheckInfo { u64 sq[7]; u64 disc; int eks; };
    CheckInfo check_info() const;
    bool gives_check(Move m, const CheckInfo& ci) const;
    bool see_ge(Move m, int threshold) const;
    bool is_draw(int search_ply) const;
    bool has_non_pawns(Color c) const { return pieces(c) & ~pieces(PAWN) & ~pieces(KING); }

    void make_move(Move m);
    void unmake_move(Move m);
    void make_null();
    void unmake_null();
    u64 key_after(Move m) const;

    std::string move_to_uci(Move m) const;
    Move uci_to_move(const std::string& s) const;

private:
    void put(Piece p, int sq);
    void remove(int sq);
    void move_piece(int from, int to);
    void update_check_info();
    void compute_keys(StateInfo& s) const;

    Piece board[64];
    u64 by_type[6];
    u64 by_color[2];
    Color stm;
    int ply;
    int sp;                    // índice do estado actual
    StateInfo states[1024];
    mutable AmeacaDelta tds[1024];   // variação das ameaças por nível, calculada pela avaliação quando precisa
    int castle_mask[64];
    mutable PositionViews views;
};

extern const char* PIECE_CHARS;
