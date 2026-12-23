#include "movegen.h"

static inline void add_promos(MoveList& l, int from, int to, bool cap, GenType t) {
    if (t != QUIET) l.add(Move(from, to, cap ? MF_PQC : MF_PQ));
    if (cap ? t != QUIET : t != NOISY) {
        l.add(Move(from, to, cap ? MF_PNC : MF_PN));
        l.add(Move(from, to, cap ? MF_PBC : MF_PB));
        l.add(Move(from, to, cap ? MF_PRC : MF_PR));
    }
}

template <Color Us>
static void gen_pawns(const Position& pos, MoveList& l, GenType t, u64 target) {
    constexpr Color Them = Us == WHITE ? BLACK : WHITE;
    constexpr int Up = Us == WHITE ? 8 : -8;
    constexpr u64 Rank7 = Us == WHITE ? (RANK_1 << 48) : (RANK_1 << 8);
    constexpr u64 Rank3 = Us == WHITE ? (RANK_1 << 16) : (RANK_1 << 40);
    const u64 pawns = pos.pieces(Us, PAWN);
    const u64 empty = ~pos.pieces();
    const u64 enemies = pos.pieces(Them) & target;
    const u64 promo = pawns & Rank7, rest = pawns & ~Rank7;

    if (t != NOISY) {
        u64 one = shift_up<Us>(rest) & empty;
        u64 two = shift_up<Us>(one & Rank3) & empty;
        one &= target; two &= target;
        while (one) { int to = pop_lsb(one); l.add(Move(to - Up, to, MF_QUIET)); }
        while (two) { int to = pop_lsb(two); l.add(Move(to - 2 * Up, to, MF_DOUBLE)); }
    }
    if (promo) {
        u64 p = shift_up<Us>(promo) & empty & target;
        while (p) { int to = pop_lsb(p); add_promos(l, to - Up, to, false, t); }
        u64 b = promo;
        while (b) {
            int from = pop_lsb(b);
            u64 caps = PAWN_ATT[Us][from] & enemies;
            while (caps) add_promos(l, from, pop_lsb(caps), true, t);
        }
    }
    if (t != QUIET) {
        u64 b = rest;
        while (b) {
            int from = pop_lsb(b);
            u64 caps = PAWN_ATT[Us][from] & enemies;
            while (caps) l.add(Move(from, pop_lsb(caps), MF_CAPTURE));
        }
        int ep = pos.state().ep;
        if (ep >= 0) {
            int capsq = ep - Up;
            // em xeque, o en passant só serve se captura o peão que dá xeque ou tapa a linha
            if ((target & (bb(ep) | bb(capsq)))) {
                u64 att = PAWN_ATT[Them][ep] & rest;
                while (att) l.add(Move(pop_lsb(att), ep, MF_EP));
            }
        }
    }
}

template <Color Us>
static void gen_all(const Position& pos, MoveList& l, GenType t) {
    const int ksq = pos.king_sq(Us);
    const u64 checkers = pos.checkers();
    const u64 occ = pos.pieces();
    const u64 enemies = pos.pieces(~Us);
    const u64 empty = ~occ;
    u64 kind_mask = t == NOISY ? enemies : (t == QUIET ? empty : ~pos.pieces(Us));

    if (!more_than_one(checkers)) {
        u64 target = checkers ? (BETWEEN[ksq][lsb(checkers)] | checkers) : ~0ULL;
        gen_pawns<Us>(pos, l, t, target);
        for (PieceType pt : {KNIGHT, BISHOP, ROOK, QUEEN}) {
            u64 b = pos.pieces(Us, pt);
            while (b) {
                int from = pop_lsb(b);
                u64 a = attacks_of(pt, from, occ) & kind_mask & target;
                while (a) { int to = pop_lsb(a); l.add(Move(from, to, (enemies & bb(to)) ? MF_CAPTURE : MF_QUIET)); }
            }
        }
        if (t != NOISY && !checkers) {
            const StateInfo& s = pos.state();
            if (Us == WHITE) {
                if ((s.castling & WK) && !(occ & 0x60ULL) && !pos.attacked_by(BLACK, 5, occ) && !pos.attacked_by(BLACK, 6, occ))
                    l.add(Move(4, 6, MF_KCASTLE));
                if ((s.castling & WQ) && !(occ & 0x0EULL) && !pos.attacked_by(BLACK, 3, occ) && !pos.attacked_by(BLACK, 2, occ))
                    l.add(Move(4, 2, MF_QCASTLE));
            } else {
                if ((s.castling & BK) && !(occ & (0x60ULL << 56)) && !pos.attacked_by(WHITE, 61, occ) && !pos.attacked_by(WHITE, 62, occ))
                    l.add(Move(60, 62, MF_KCASTLE));
                if ((s.castling & BQ) && !(occ & (0x0EULL << 56)) && !pos.attacked_by(WHITE, 59, occ) && !pos.attacked_by(WHITE, 58, occ))
                    l.add(Move(60, 58, MF_QCASTLE));
            }
        }
    }
    u64 a = KING_ATT[ksq] & kind_mask;
    while (a) { int to = pop_lsb(a); l.add(Move(ksq, to, (enemies & bb(to)) ? MF_CAPTURE : MF_QUIET)); }
}

void generate(const Position& pos, MoveList& list, GenType type) {
    if (pos.side_to_move() == WHITE) gen_all<WHITE>(pos, list, type);
    else gen_all<BLACK>(pos, list, type);
}

void generate_legal(Position& pos, MoveList& list) {
    MoveList tmp;
    generate(pos, tmp, ALL);
    list.n = 0;
    for (Move m : tmp)
        if (pos.is_legal(m)) list.add(m);
}

// Referência: o que a geração completa aceita. Mantida só para o teste de equivalência.
bool Position::is_pseudo_legal_ref(Move m) const {
    if (m.is_null()) return false;
    Piece pc = board[m.from()];
    if (pc == NO_PIECE || color_of(pc) != stm) return false;
    MoveList l;
    generate(*this, l, m.is_capture() || m.flag() == MF_PQ ? NOISY : QUIET);
    for (Move x : l) if (x == m) return true;
    return false;
}

// Verificação directa (antes gerava a lista inteira de lances por cada lance da TT, killer e contra-lance).
// Caminho rápido: sem xeque e lance calmo/duplo/captura simples. Tudo o resto (xeque, roque, en passant,
// promoções) cai na referência, para ficar bit a bit igual.
bool Position::is_pseudo_legal(Move m) const {
    if (m.is_null()) return false;
    const int from = m.from(), to = m.to(), fl = m.flag();
    Piece pc = board[from];
    if (pc == NO_PIECE || color_of(pc) != stm) return false;
    if (checkers() || (fl != MF_QUIET && fl != MF_DOUBLE && fl != MF_CAPTURE)) return is_pseudo_legal_ref(m);
    const PieceType pt = type_of(pc);
    const u64 occ = pieces(), enemies = pieces(~stm);
    const bool to_enemy = (enemies & bb(to)) != 0, to_empty = !(occ & bb(to));
    if (pt == PAWN) {
        const int rank = from >> 3;
        const bool white = stm == WHITE;
        if (rank == (white ? 6 : 1)) return false;                 // na 7.ª fila só há promoções
        const int up = white ? 8 : -8;
        if (fl == MF_QUIET) return to == from + up && to_empty;
        if (fl == MF_DOUBLE) return rank == (white ? 1 : 6) && to == from + 2 * up && to_empty && !(occ & bb(from + up));
        return to_enemy && (PAWN_ATT[stm][from] & bb(to));         // MF_CAPTURE
    }
    if (fl == MF_DOUBLE) return false;
    if (fl == MF_QUIET && !to_empty) return false;
    if (fl == MF_CAPTURE && !to_enemy) return false;
    return (attacks_of(pt, from, occ) & bb(to)) != 0;
}

Move Position::uci_to_move(const std::string& s) const {
    MoveList l;
    generate(*this, l, ALL);
    for (Move m : l)
        if (move_to_uci(m) == s && is_legal(m)) return m;
    return Move();
}
