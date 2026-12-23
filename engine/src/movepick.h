// BOTKILL V9 — selecção de lances por fases (não se ordena a lista inteira).
// Procura: TT -> capturas boas (SEE >= 0) -> killer -> contra-lance -> calmos (história) -> capturas más.
// Quiescência: TT -> capturas (e, em xeque, todas as evasões).
// Ataque descoberto: um lance calmo de uma peça nossa que tapa uma linha nossa contra a dama, torre
// ou rei deles, e que sai dessa linha, ganha prioridade e é marcado (a procura não o poda).
#pragma once
#include "movegen.h"
#include "history.h"
#include "params.h"

static const int MVV[7] = {100, 300, 320, 500, 900, 0, 0};

class MovePicker {
public:
    enum Stage { TT_MOVE, GEN_NOISY, GOOD_NOISY, KILLER, COUNTER, GEN_QUIET, QUIETS, BAD_NOISY,
                 QS_TT, QS_GEN, QS_NOISY, EV_TT, EV_GEN, EV_ALL, DONE };

    // procura principal
    MovePicker(const Position& p, const Histories& h, Move tt, Move killer, Move counter,
               const ContHist* const* cont, bool skip_quiets_allowed = true)
        : pos(p), hist(h), ttm(tt), killer(killer), counter(counter), conth(cont) {
        (void)skip_quiets_allowed;
        stage = pos.in_check() ? EV_TT : TT_MOVE;
        if (ttm.is_null() || !pos.is_pseudo_legal(ttm)) { ttm = Move(); stage = Stage(stage + 1); }
    }
    // quiescência
    MovePicker(const Position& p, const Histories& h, Move tt)
        : pos(p), hist(h), ttm(tt), conth(nullptr) {
        stage = pos.in_check() ? EV_TT : QS_TT;
        qs = true;
        if (ttm.is_null() || !pos.is_pseudo_legal(ttm) || (!pos.in_check() && !ttm.is_capture() && ttm.flag() != MF_PQ)) {
            ttm = Move(); stage = Stage(stage + 1);
        }
    }

    bool skip_quiets = false;
    bool last_discovers = false;   // o último lance devolvido é um ataque descoberto

    Move next() {
        last_discovers = false;
        for (;;) {
            switch (stage) {
            case TT_MOVE: case QS_TT: case EV_TT:
                stage = Stage(stage + 1);
                return ttm;
            case GEN_NOISY: case QS_GEN:
                list.n = 0; generate(pos, list, NOISY); score_noisy(); cur = 0; nbad = 0;
                stage = Stage(stage + 1);
                break;
            case GOOD_NOISY:
                while (cur < list.n) {
                    int i = pick_best();
                    Move m = list.m[i];
                    if (m == ttm) continue;
                    if (!pos.see_ge(m, -scores[i] / 32)) { bad[nbad++] = m; continue; }
                    return m;
                }
                stage = KILLER;
                break;
            case KILLER:
                stage = COUNTER;
                if (!skip_quiets && killer != ttm && !killer.is_null() && !killer.is_capture() && !killer.is_promo() && pos.is_pseudo_legal(killer)) return killer;
                break;
            case COUNTER:
                stage = GEN_QUIET;
                if (!skip_quiets && counter != ttm && counter != killer && !counter.is_null() && !counter.is_capture() && !counter.is_promo() &&
                    pos.is_pseudo_legal(counter)) return counter;
                break;
            case GEN_QUIET:
                if (!skip_quiets) { list.n = 0; generate(pos, list, QUIET); score_quiet(); cur = 0; }
                else list.n = cur = 0;
                stage = QUIETS;
                break;
            case QUIETS:
                while (!skip_quiets && cur < list.n) {
                    int i = pick_best();
                    Move m = list.m[i];
                    if (m == ttm || m == killer || m == counter) continue;
                    last_discovers = disc_flag[i];
                    last_score = scores[i];
                    return m;
                }
                stage = BAD_NOISY; cur = 0;
                break;
            case BAD_NOISY:
                while (cur < nbad) { Move m = bad[cur++]; if (m != ttm) return m; }
                stage = DONE;
                break;
            case QS_NOISY:
                while (cur < list.n) {
                    int i = pick_best();
                    Move m = list.m[i];
                    if (m != ttm) return m;
                }
                stage = DONE;
                break;
            case EV_GEN:
                list.n = 0; generate(pos, list, ALL); score_evasions(); cur = 0;
                stage = EV_ALL;
                break;
            case EV_ALL:
                while (cur < list.n) {
                    int i = pick_best();
                    Move m = list.m[i];
                    if (m != ttm) return m;
                }
                stage = DONE;
                break;
            case DONE:
                return Move();
            }
        }
    }
    int last_score = 0;
    Stage stage;

private:
    int pick_best() {
        int b = cur;
        for (int i = cur + 1; i < list.n; i++) if (scores[i] > scores[b]) b = i;
        std::swap(list.m[b], list.m[cur]); std::swap(scores[b], scores[cur]); std::swap(disc_flag[b], disc_flag[cur]);
        return cur++;
    }
    void score_noisy() {
        for (int i = 0; i < list.n; i++) {
            Move m = list.m[i];
            Piece pc = pos.piece_on(m.from());
            PieceType cap = m.is_ep() ? PAWN : (pos.piece_on(m.to()) == NO_PIECE ? NO_PIECE_TYPE : type_of(pos.piece_on(m.to())));
            int s = (cap == NO_PIECE_TYPE ? 0 : MVV[cap] * 16);
            if (m.is_promo()) s += MVV[m.promo_type()] * 16;
            if (cap != NO_PIECE_TYPE && cap != KING) s += hist.capture[pc][m.to()][cap];
            scores[i] = s; disc_flag[i] = false;
        }
    }
    void score_quiet() {
        const Color us = pos.side_to_move(), them = ~us;
        const u64 occ = pos.pieces();
        // ameaças do adversário (para a história indexada por ameaças)
        u64 threats = enemy_threats(pos);
        // descobridores: (peça nossa que tapa, linha que deixa de tapar)
        int nd = 0; int dsq[12]; u64 dline[12];
        u64 targets = pos.pieces(them, QUEEN) | pos.pieces(them, ROOK) | pos.pieces(them, KING);
        u64 diag = pos.pieces(us, BISHOP) | pos.pieces(us, QUEEN), orth = pos.pieces(us, ROOK) | pos.pieces(us, QUEEN);
        while (targets && nd < 12) {
            int t = pop_lsb(targets);
            PieceType tt = type_of(pos.piece_on(t));
            u64 snipers = (bishop_att(t, 0) & diag) | (rook_att(t, 0) & orth);
            while (snipers && nd < 12) {
                int s = pop_lsb(snipers);
                // só conta se a peça descoberta valer mais do que a que ataca (ou for o rei)
                if (tt != KING && MVV[type_of(pos.piece_on(s))] >= MVV[tt]) continue;
                u64 b = BETWEEN[t][s] & occ;
                if (b && !more_than_one(b) && (b & pos.pieces(us))) { dsq[nd] = lsb(b); dline[nd] = LINE[t][s]; nd++; }
            }
        }
        // Stockfish: casas atacadas por uma peça de menor valor, por tipo da peça que se move.
        u64 lesser[7] = {0, 0, 0, 0, 0, 0, 0}, chk[7] = {0, 0, 0, 0, 0, 0, 0};
        if (P::ord_threat) {
            u64 pa = pawn_attacks_bb(them, pos.pieces(them, PAWN)), minor = 0, rk = 0;
            for (u64 b = pos.pieces(them, KNIGHT); b;) minor |= KNIGHT_ATT[pop_lsb(b)];
            for (u64 b = pos.pieces(them, BISHOP); b;) minor |= bishop_att(pop_lsb(b), occ);
            for (u64 b = pos.pieces(them, ROOK); b;) rk |= rook_att(pop_lsb(b), occ);
            lesser[KNIGHT] = lesser[BISHOP] = pa;
            lesser[ROOK] = pa | minor;
            lesser[QUEEN] = lesser[ROOK] | rk;
        }
        if (P::ord_check) {
            const int ks = pos.king_sq(them);
            chk[PAWN] = PAWN_ATT[them][ks];
            chk[KNIGHT] = KNIGHT_ATT[ks];
            chk[BISHOP] = bishop_att(ks, occ);
            chk[ROOK] = rook_att(ks, occ);
            chk[QUEEN] = chk[BISHOP] | chk[ROOK];
        }
        static const int SFV[7] = {208, 781, 825, 1276, 2538, 0, 0};
        for (int i = 0; i < list.n; i++) {
            Move m = list.m[i];
            int from = m.from(), to = m.to();
            Piece pc = pos.piece_on(from);
            const PieceType pt = type_of(pc);
            const int main = hist.quiet[us][bool(threats & bb(from))][bool(threats & bb(to))][from * 64 + to];
            int s = P::ord_main2 ? 2 * main : main;
            if (conth[0]) s += (*conth[0])[pc][to];
            if (conth[1]) s += (*conth[1])[pc][to];
            if (conth[2]) s += (*conth[2])[pc][to];
            if (P::cont36) {
                if (conth[3]) s += (*conth[3])[pc][to];
                if (conth[4]) s += (*conth[4])[pc][to];
            }
            if (P::pawn_hist_on) s += 2 * hist.pawn_hist[pos.state().pawn_key & 1023][pc][to];
            bool d = false;
            for (int k = 0; k < nd; k++) if (dsq[k] == from && !(dline[k] & bb(to))) d = true;
            if (d) s += 20000;
            // sair de uma casa atacada por peça menor vale; entrar numa atacada custa
            if (P::ord_threat)
                s += SFV[pt] * P::ord_threat_mult * (int(bool(lesser[pt] & bb(from))) - int(bool(lesser[pt] & bb(to))));
            if (P::ord_check && (chk[pt] & bb(to)) && pos.see_ge(m, -P::ord_check_see)) s += P::ord_check_bonus;
            scores[i] = s; disc_flag[i] = d;
        }
    }
    void score_evasions() {
        for (int i = 0; i < list.n; i++) {
            Move m = list.m[i];
            Piece pc = pos.piece_on(m.from());
            if (m.is_capture()) {
                PieceType cap = m.is_ep() ? PAWN : type_of(pos.piece_on(m.to()));
                scores[i] = 1000000 + MVV[cap] * 16 - MVV[type_of(pc)];
            } else {
                int s = hist.quiet[pos.side_to_move()][0][0][m.from() * 64 + m.to()];
                if (conth && conth[0]) s += (*conth[0])[pc][m.to()];
                scores[i] = s;
            }
            disc_flag[i] = false;
        }
    }

    const Position& pos;
    const Histories& hist;
    Move ttm, killer, counter;
    const ContHist* const* conth;
    bool qs = false;
    MoveList list;
    int scores[MAX_MOVES];
    bool disc_flag[MAX_MOVES];
    union { Move bad[MAX_MOVES]; };   // sem zerar: só as nbad primeiras são lidas
    int cur = 0, nbad = 0;
};
