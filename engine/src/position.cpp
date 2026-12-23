#include "position.h"
#include "ameacas.h"
#include <sstream>
#include <cstring>

const char* PIECE_CHARS = "PNBRQKpnbrqk";

namespace Zobrist {
u64 psq[12][64], castling[16], ep[8], side;
}

static u64 zrng = 0x2545F4914F6CDD1DULL;
static u64 zrand() { zrng ^= zrng >> 12; zrng ^= zrng << 25; zrng ^= zrng >> 27; return zrng * 2685821657736338717ULL; }

void Position::init() {
    for (auto& p : Zobrist::psq) for (auto& s : p) s = zrand();
    for (auto& c : Zobrist::castling) c = zrand();
    for (auto& e : Zobrist::ep) e = zrand();
    Zobrist::side = zrand();
}

void Position::put(Piece p, int sq) {
    board[sq] = p;
    by_type[type_of(p)] |= bb(sq);
    by_color[color_of(p)] |= bb(sq);
}
void Position::remove(int sq) {
    Piece p = board[sq];
    by_type[type_of(p)] ^= bb(sq);
    by_color[color_of(p)] ^= bb(sq);
    board[sq] = NO_PIECE;
}
void Position::move_piece(int from, int to) {
    Piece p = board[from];
    u64 m = bb(from) | bb(to);
    by_type[type_of(p)] ^= m;
    by_color[color_of(p)] ^= m;
    board[from] = NO_PIECE;
    board[to] = p;
}

u64 Position::attackers_to(int sq, u64 occ) const {
    return (PAWN_ATT[BLACK][sq] & pieces(WHITE, PAWN)) | (PAWN_ATT[WHITE][sq] & pieces(BLACK, PAWN)) |
           (KNIGHT_ATT[sq] & pieces(KNIGHT)) | (KING_ATT[sq] & pieces(KING)) |
           (rook_att(sq, occ) & pieces(ROOK, QUEEN)) | (bishop_att(sq, occ) & pieces(BISHOP, QUEEN));
}

bool Position::attacked_by(Color c, int sq, u64 occ) const {
    return (PAWN_ATT[~c][sq] & pieces(c, PAWN)) || (KNIGHT_ATT[sq] & pieces(c, KNIGHT)) ||
           (KING_ATT[sq] & pieces(c, KING)) ||
           (rook_att(sq, occ) & (pieces(c, ROOK) | pieces(c, QUEEN))) ||
           (bishop_att(sq, occ) & (pieces(c, BISHOP) | pieces(c, QUEEN)));
}

u64 Position::attacks_by(Color c) const {
    const unsigned bit = 1u << c;
    if (!(views.valid & bit)) {
        const u64 occ = pieces();
        u64 t = pawn_attacks_bb(c, pieces(c, PAWN));
        for (PieceType pt : {KNIGHT, BISHOP, ROOK, QUEEN, KING}) {
            u64 b = pieces(c, pt);
            while (b) t |= attacks_of(pt, pop_lsb(b), occ);
        }
        views.attacks[c] = t;
        views.valid |= bit;
    }
    return views.attacks[c];
}

void Position::compute_keys(StateInfo& s) const {
    s.key = s.pawn_key = s.nonpawn_key[0] = s.nonpawn_key[1] = 0;
    for (int sq = 0; sq < 64; sq++) {
        Piece p = board[sq];
        if (p == NO_PIECE) continue;
        s.key ^= Zobrist::psq[p][sq];
        if (type_of(p) == PAWN) s.pawn_key ^= Zobrist::psq[p][sq];
        else s.nonpawn_key[color_of(p)] ^= Zobrist::psq[p][sq];
    }
    s.key ^= Zobrist::castling[s.castling];
    if (s.ep >= 0) s.key ^= Zobrist::ep[file_of(s.ep)];
    if (stm == BLACK) s.key ^= Zobrist::side;
}

void Position::update_check_info() {
    StateInfo& s = states[sp];
    s.checkers = attackers_to(king_sq(stm), pieces()) & pieces(~stm);
    for (int c = 0; c < 2; c++) {
        Color us = Color(c);
        int ksq = king_sq(us);
        s.blockers[c] = s.pinners[c] = 0;
        u64 snipers = ((rook_att(ksq, 0) & pieces(ROOK, QUEEN)) | (bishop_att(ksq, 0) & pieces(BISHOP, QUEEN))) & pieces(~us);
        u64 occ = pieces() ^ snipers;
        while (snipers) {
            int sn = pop_lsb(snipers);
            u64 b = BETWEEN[ksq][sn] & occ;
            if (b && !more_than_one(b)) {
                s.blockers[c] |= b;
                if (b & pieces(us)) s.pinners[c] |= bb(sn);
            }
        }
    }
}

bool Position::set_fen(const std::string& fen) {
    views.invalidate();
    for (int i = 0; i < 64; i++) board[i] = NO_PIECE;
    std::memset(by_type, 0, sizeof(by_type));
    std::memset(by_color, 0, sizeof(by_color));
    std::istringstream in(fen);
    std::string pos, side, cast, ep;
    int r50 = 0, full = 1;
    in >> pos >> side >> cast >> ep;
    if (!(in >> r50)) r50 = 0;
    if (!(in >> full)) full = 1;
    int sq = 56;
    for (char ch : pos) {
        if (ch == '/') sq -= 16;
        else if (ch >= '1' && ch <= '8') sq += ch - '0';
        else {
            const char* p = strchr(PIECE_CHARS, ch);
            if (!p || sq < 0 || sq > 63) return false;
            put(Piece(p - PIECE_CHARS), sq++);
        }
    }
    if (popcount(pieces(WHITE, KING)) != 1 || popcount(pieces(BLACK, KING)) != 1) return false;
    stm = side == "b" ? BLACK : WHITE;
    sp = 0;
    StateInfo& s = states[0];
    s = StateInfo{};
    s.castling = 0;
    for (char ch : cast) {
        if (ch == 'K') s.castling |= WK;
        if (ch == 'Q') s.castling |= WQ;
        if (ch == 'k') s.castling |= BK;
        if (ch == 'q') s.castling |= BQ;
    }
    // só direitos coerentes com o tabuleiro
    if (board[4] != W_KING || board[7] != W_ROOK) s.castling &= ~WK;
    if (board[4] != W_KING || board[0] != W_ROOK) s.castling &= ~WQ;
    if (board[60] != B_KING || board[63] != B_ROOK) s.castling &= ~BK;
    if (board[60] != B_KING || board[56] != B_ROOK) s.castling &= ~BQ;
    s.ep = -1;
    if (ep.size() == 2 && ep[0] >= 'a' && ep[0] <= 'h') {
        int e = make_sq(ep[0] - 'a', ep[1] - '1');
        // só se um peão de quem joga a puder capturar (a chave fica igual entre transposições)
        if (PAWN_ATT[~stm][e] & pieces(stm, PAWN)) s.ep = e;
    }
    s.rule50 = r50;
    s.plies_from_null = 0;
    s.captured = NO_PIECE;
    s.dirty.n = 0;
    ply = 2 * (full - 1) + (stm == BLACK);
    for (int i = 0; i < 64; i++) castle_mask[i] = 15;
    castle_mask[4] = 15 & ~(WK | WQ); castle_mask[7] = 15 & ~WK; castle_mask[0] = 15 & ~WQ;
    castle_mask[60] = 15 & ~(BK | BQ); castle_mask[63] = 15 & ~BK; castle_mask[56] = 15 & ~BQ;
    compute_keys(s);
    update_check_info();
    // o lado que não joga não pode estar em xeque
    if (attackers_to(king_sq(~stm), pieces()) & pieces(stm)) return false;
    return true;
}

std::string Position::fen() const {
    std::string f;
    for (int r = 7; r >= 0; r--) {
        int empty = 0;
        for (int fl = 0; fl < 8; fl++) {
            Piece p = board[make_sq(fl, r)];
            if (p == NO_PIECE) { empty++; continue; }
            if (empty) { f += char('0' + empty); empty = 0; }
            f += PIECE_CHARS[p];
        }
        if (empty) f += char('0' + empty);
        if (r) f += '/';
    }
    const StateInfo& s = states[sp];
    f += stm == WHITE ? " w " : " b ";
    std::string c;
    if (s.castling & WK) c += 'K';
    if (s.castling & WQ) c += 'Q';
    if (s.castling & BK) c += 'k';
    if (s.castling & BQ) c += 'q';
    f += c.empty() ? "-" : c;
    f += ' ';
    if (s.ep >= 0) { f += char('a' + file_of(s.ep)); f += char('1' + rank_of(s.ep)); }
    else f += '-';
    f += ' ' + std::to_string(s.rule50) + ' ' + std::to_string(ply / 2 + 1);
    return f;
}

void Position::make_move(Move m) {
    views.invalidate();
    const StateInfo& prev = states[sp];
    StateInfo& s = states[++sp];
    s.key = prev.key ^ Zobrist::side;
    s.pawn_key = prev.pawn_key;
    s.nonpawn_key[0] = prev.nonpawn_key[0];
    s.nonpawn_key[1] = prev.nonpawn_key[1];
    s.castling = prev.castling;
    s.rule50 = prev.rule50 + 1;
    s.plies_from_null = prev.plies_from_null + 1;
    s.ep = -1;
    s.captured = NO_PIECE;
    DirtyPiece& d = s.dirty;
    d.n = 0;
    if (prev.ep >= 0) s.key ^= Zobrist::ep[file_of(prev.ep)];

    const Color us = stm, them = ~stm;
    const int from = m.from(), to = m.to(), flag = m.flag();
    const Piece pc = board[from];
    const PieceType pt = type_of(pc);
    auto key_piece = [&](Piece p, int sq) {
        s.key ^= Zobrist::psq[p][sq];
        if (type_of(p) == PAWN) s.pawn_key ^= Zobrist::psq[p][sq];
        else s.nonpawn_key[color_of(p)] ^= Zobrist::psq[p][sq];
    };

    if (flag == MF_KCASTLE || flag == MF_QCASTLE) {
        int rf = flag == MF_KCASTLE ? from + 3 : from - 4;
        int rt = flag == MF_KCASTLE ? from + 1 : from - 1;
        Piece rook = board[rf];
        move_piece(from, to); move_piece(rf, rt);
        key_piece(pc, from); key_piece(pc, to); key_piece(rook, rf); key_piece(rook, rt);
        d.n = 2; d.pc[0] = pc; d.from[0] = from; d.to[0] = to; d.pc[1] = rook; d.from[1] = rf; d.to[1] = rt;
    } else {
        int capsq = flag == MF_EP ? (us == WHITE ? to - 8 : to + 8) : to;
        if (m.is_capture()) {
            Piece cap = board[capsq];
            s.captured = cap;
            key_piece(cap, capsq);
            remove(capsq);
            s.rule50 = 0;
            d.pc[1] = cap; d.from[1] = capsq; d.to[1] = 64;
            d.n = 2;
        }
        move_piece(from, to);
        key_piece(pc, from); key_piece(pc, to);
        d.pc[0] = pc; d.from[0] = from; d.to[0] = to;
        if (d.n == 0) d.n = 1;
        if (pt == PAWN) {
            s.rule50 = 0;
            if (flag == MF_DOUBLE) {
                int e = (from + to) / 2;
                if (PAWN_ATT[us][e] & pieces(them, PAWN)) { s.ep = e; s.key ^= Zobrist::ep[file_of(e)]; }
            } else if (m.is_promo()) {
                Piece np = make_piece(us, m.promo_type());
                key_piece(pc, to);
                remove(to);
                put(np, to);
                key_piece(np, to);
                // o peão sai do tabuleiro e entra a peça nova
                d.to[0] = 64;
                d.pc[d.n] = np; d.from[d.n] = 64; d.to[d.n] = to; d.n++;
            }
        }
    }
    if (s.castling && (castle_mask[from] != 15 || castle_mask[to] != 15)) {
        s.key ^= Zobrist::castling[s.castling];
        s.castling &= castle_mask[from] & castle_mask[to];
        s.key ^= Zobrist::castling[s.castling];
    }
    stm = them;
    ply++;
    update_check_info();
    tds[sp].pronto = false;   // V16: a variação das ameaças é calculada pela avaliação, se precisar
}

void Position::unmake_move(Move m) {
    views.invalidate();
    StateInfo& s = states[sp];
    stm = ~stm;
    ply--;
    const Color us = stm;
    const int from = m.from(), to = m.to(), flag = m.flag();
    if (flag == MF_KCASTLE || flag == MF_QCASTLE) {
        int rf = flag == MF_KCASTLE ? from + 3 : from - 4;
        int rt = flag == MF_KCASTLE ? from + 1 : from - 1;
        move_piece(to, from); move_piece(rt, rf);
    } else {
        if (m.is_promo()) { remove(to); put(make_piece(us, PAWN), to); }
        move_piece(to, from);
        if (s.captured != NO_PIECE) {
            int capsq = flag == MF_EP ? (us == WHITE ? to - 8 : to + 8) : to;
            put(s.captured, capsq);
        }
    }
    sp--;
}

void Position::make_null() {
    const StateInfo& prev = states[sp];
    StateInfo& s = states[++sp];
    s = prev;
    s.key ^= Zobrist::side;
    if (prev.ep >= 0) s.key ^= Zobrist::ep[file_of(prev.ep)];
    s.ep = -1;
    s.rule50 = prev.rule50 + 1;
    s.plies_from_null = 0;
    s.captured = NO_PIECE;
    s.dirty.n = 0;
    tds[sp].na[0] = tds[sp].na[1] = tds[sp].ns[0] = tds[sp].ns[1] = 0;   // as ameaças não dependem de quem joga
    tds[sp].full[0] = tds[sp].full[1] = false;
    tds[sp].pronto = true;
    stm = ~stm;
    ply++;
    update_check_info();
}

void Position::unmake_null() { stm = ~stm; ply--; sp--; }

u64 Position::key_after(Move m) const {
    Piece pc = board[m.from()];
    u64 k = states[sp].key ^ Zobrist::side ^ Zobrist::psq[pc][m.from()] ^ Zobrist::psq[pc][m.to()];
    if (board[m.to()] != NO_PIECE) k ^= Zobrist::psq[board[m.to()]][m.to()];
    return k;
}

bool Position::is_legal(Move m) const {
    const Color us = stm;
    const int from = m.from(), to = m.to();
    const int ksq = king_sq(us);
    if (m.is_ep()) {
        int capsq = us == WHITE ? to - 8 : to + 8;
        u64 occ = (pieces() ^ bb(from) ^ bb(capsq)) | bb(to);
        return !(rook_att(ksq, occ) & (pieces(~us, ROOK) | pieces(~us, QUEEN))) &&
               !(bishop_att(ksq, occ) & (pieces(~us, BISHOP) | pieces(~us, QUEEN)));
    }
    if (m.is_castle()) return true;   // a geração já verificou casas atacadas e xeque
    if (type_of(board[from]) == KING) return !attacked_by(~us, to, pieces() ^ bb(from));
    return !(states[sp].blockers[us] & bb(from)) || (LINE[from][to] & bb(ksq));
}

bool Position::gives_check(Move m) const {
    const Color us = stm, them = ~stm;
    const int from = m.from(), to = m.to();
    const int eks = king_sq(them);
    PieceType pt = m.is_promo() ? m.promo_type() : type_of(board[from]);
    u64 occ = (pieces() ^ bb(from)) | bb(to);
    if (m.is_ep()) occ ^= bb(us == WHITE ? to - 8 : to + 8);
    int psq_to = to;
    if (m.is_castle()) {
        int rt = m.flag() == MF_KCASTLE ? from + 1 : from - 1;
        int rf = m.flag() == MF_KCASTLE ? from + 3 : from - 4;
        occ = (pieces() ^ bb(from) ^ bb(rf)) | bb(to) | bb(rt);
        return rook_att(rt, occ) & bb(eks);
    }
    // xeque directo
    if (pt == PAWN) { if (PAWN_ATT[us][psq_to] & bb(eks)) return true; }
    else if (attacks_of(pt, psq_to, occ) & bb(eks)) return true;
    // xeque descoberto (e ep / promoção, por ocupação)
    u64 sliders = (pieces(us, ROOK) | pieces(us, QUEEN)) & ~bb(from);
    u64 diag = (pieces(us, BISHOP) | pieces(us, QUEEN)) & ~bb(from);
    return (rook_att(eks, occ) & sliders) || (bishop_att(eks, occ) & diag);
}

Position::CheckInfo Position::check_info() const {
    CheckInfo ci;
    const Color them = ~stm;
    const int eks = king_sq(them);
    const u64 occ = pieces();
    ci.eks = eks;
    ci.sq[PAWN] = PAWN_ATT[them][eks];
    ci.sq[KNIGHT] = attacks_of(KNIGHT, eks, occ);
    ci.sq[BISHOP] = bishop_att(eks, occ);
    ci.sq[ROOK] = rook_att(eks, occ);
    ci.sq[QUEEN] = ci.sq[BISHOP] | ci.sq[ROOK];
    ci.sq[KING] = 0;
    ci.sq[6] = 0;
    ci.disc = states[sp].blockers[them] & pieces(stm);
    return ci;
}

// Igual a gives_check(m) para lances legais (prova: tests/test_check.cpp). Promoção, en passant e roque
// mudam a ocupação de forma especial: caem na referência.
bool Position::gives_check(Move m, const CheckInfo& ci) const {
    if (m.is_promo() || m.is_ep() || m.is_castle()) return gives_check(m);
    const int from = m.from(), to = m.to();
    if (ci.sq[type_of(board[from])] & bb(to)) return true;
    return (ci.disc & bb(from)) && !(LINE[from][to] & bb(ci.eks));
}

static const int SEE_VAL[7] = {100, 300, 300, 500, 900, 20000, 0};

bool Position::see_ge(Move m, int threshold) const {
    if (m.is_castle() || m.is_promo() || m.is_ep()) return 0 >= threshold;
    int from = m.from(), to = m.to();
    int swap = SEE_VAL[board[to] == NO_PIECE ? 6 : type_of(board[to])] - threshold;
    if (swap < 0) return false;
    swap = SEE_VAL[type_of(board[from])] - swap;
    if (swap <= 0) return true;
    u64 occ = pieces() ^ bb(from) ^ bb(to);
    Color side = stm;
    u64 attackers = attackers_to(to, occ);
    int res = 1;
    u64 diag = pieces(BISHOP, QUEEN), orth = pieces(ROOK, QUEEN);
    for (;;) {
        side = ~side;
        attackers &= occ;
        u64 my = attackers & pieces(side);
        if (!my) break;
        // as peças cravadas contra o próprio rei não entram enquanto o cravador estiver no tabuleiro
        if (states[sp].pinners[side] & occ) my &= ~states[sp].blockers[side];
        if (!my) break;
        res ^= 1;
        u64 b;
        if ((b = my & pieces(PAWN))) {
            if ((swap = SEE_VAL[PAWN] - swap) < res) break;
            occ ^= bb(lsb(b));
            attackers |= bishop_att(to, occ) & diag;
        } else if ((b = my & pieces(KNIGHT))) {
            if ((swap = SEE_VAL[KNIGHT] - swap) < res) break;
            occ ^= bb(lsb(b));
        } else if ((b = my & pieces(BISHOP))) {
            if ((swap = SEE_VAL[BISHOP] - swap) < res) break;
            occ ^= bb(lsb(b));
            attackers |= bishop_att(to, occ) & diag;
        } else if ((b = my & pieces(ROOK))) {
            if ((swap = SEE_VAL[ROOK] - swap) < res) break;
            occ ^= bb(lsb(b));
            attackers |= rook_att(to, occ) & orth;
        } else if ((b = my & pieces(QUEEN))) {
            if ((swap = SEE_VAL[QUEEN] - swap) < res) break;
            occ ^= bb(lsb(b));
            attackers |= (bishop_att(to, occ) & diag) | (rook_att(to, occ) & orth);
        } else {
            // rei: só captura se o outro lado já não tiver atacantes
            return (attackers & ~pieces(side)) ? res ^ 1 : res;
        }
    }
    return bool(res);
}

bool Position::is_draw(int search_ply) const {
    const StateInfo& s = states[sp];
    if (s.rule50 >= 100) return true;
    // material insuficiente: K-K, K+menor-K
    u64 all = pieces();
    if (popcount(all) <= 3 && !(pieces(PAWN) | pieces(ROOK) | pieces(QUEEN))) return true;
    int end = std::min(s.rule50, s.plies_from_null);
    int reps = 0;
    for (int i = 4; i <= end && i <= sp; i += 2) {
        if (states[sp - i].key == s.key) {
            if (i < search_ply) return true;   // repetição dentro da árvore: empate já
            if (++reps >= 2) return true;      // três vezes no jogo
        }
    }
    return false;
}

std::string Position::move_to_uci(Move m) const {
    if (m.is_null()) return "0000";
    std::string s;
    s += char('a' + file_of(m.from())); s += char('1' + rank_of(m.from()));
    s += char('a' + file_of(m.to())); s += char('1' + rank_of(m.to()));
    if (m.is_promo()) s += "nbrq"[m.promo_type() - KNIGHT];
    return s;
}
