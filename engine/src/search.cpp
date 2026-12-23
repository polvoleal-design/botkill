#include "search.h"
#include "syzygy.h"
#include "search_context.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <algorithm>

std::atomic<bool> STOP{false};
int MOVE_OVERHEAD = 25;
TT TTABLE;
static int LMR[64][64];

std::vector<TuneParam>& tune_params() { static std::vector<TuneParam> v; return v; }

void init_search() {
    for (int d = 1; d < 64; d++)
        for (int m = 1; m < 64; m++)
            LMR[d][m] = int(P::lmr_base / 100.0 + std::log(d) * std::log(m) / (P::lmr_div / 100.0));
}

i64 elapsed_ms(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

int Worker::eval_now() { return damp50(eval_base()); }

int Worker::damp50(int v) const {
    int r50 = pos.state().rule50;
    if (r50 > 0) v = v * std::max(0, P::r50_damp - r50) / P::r50_damp;
    return v;
}

int Worker::eval_base() {
    int v = nn.evaluate(pos);
    if (P::eval_mult != 100) v = v * P::eval_mult / 100;
    if (P::esc_on) {
        // escala por fase (interpolação linear entre 8, 13, 20 e 28 peças)
        static const int N[4] = {8, 13, 20, 28};
        const int S[4] = {P::esc_8, P::esc_13, P::esc_20, 1024};
        int n = popcount(pos.pieces()), e;
        if (n >= N[3]) e = S[3];
        else if (n <= N[0]) e = S[0];
        else { int i = 0; while (n > N[i + 1]) i++; e = S[i] + (S[i + 1] - S[i]) * (n - N[i]) / (N[i + 1] - N[i]); }
        v = v * e / 1024;
    }
    return v;
}

Worker::Worker() { hist = new Histories(); hist->clear(); }
Worker::~Worker() { delete hist; }

bool Worker::time_up() {
    if (STOP.load(std::memory_order_relaxed)) return true;
    if (lim.nodes && nodes >= lim.nodes) { STOP = true; return true; }
    if ((nodes & 1023) == 0 && hard_ms > 0 && elapsed_ms(start) >= hard_ms) { STOP = true; return true; }
    return false;
}

static inline u64 mix64(u64 x) {
    x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ULL; x ^= x >> 33; return x;
}
// Chaves das tabelas extra de correcção (corr_more): menores+reis, maiores+reis, nossas peças atacadas.
struct CorrKeys { int minor, major, thr; };
static inline CorrKeys corr_keys(const Position& pos) {
    const Color us = pos.side_to_move();
    const u64 kw = pos.pieces(WHITE, KING), kb = pos.pieces(BLACK, KING);
    const u64 mw = pos.pieces(WHITE, KNIGHT) | pos.pieces(WHITE, BISHOP) | kw, mb = pos.pieces(BLACK, KNIGHT) | pos.pieces(BLACK, BISHOP) | kb;
    const u64 Mw = pos.pieces(WHITE, ROOK) | pos.pieces(WHITE, QUEEN) | kw, Mb = pos.pieces(BLACK, ROOK) | pos.pieces(BLACK, QUEEN) | kb;
    return {int(mix64(mw ^ mix64(mb + 0x9e3779b97f4a7c15ULL)) & 16383), int(mix64(Mw ^ mix64(Mb + 0x632be59bd9b4e019ULL)) & 16383),
            int(mix64(pos.attacks_by(~us) & pos.pieces(us)) & 16383)};
}
static const int CORR_CONT_K[8] = {0, 0, 64, 48, 40, 40, 32, 24};   // peso relativo do par k (de 64)

int Worker::corrected(int raw, const SearchStack* ss) const {
    const Color us = pos.side_to_move();
    const StateInfo& s = pos.state();
    int cp = hist->corr_pawn[us][s.pawn_key & 16383];
    int cn = hist->corr_np[us][WHITE][s.nonpawn_key[WHITE] & 16383] + hist->corr_np[us][BLACK][s.nonpawn_key[BLACK] & 16383];
    int v = raw + (P::corr_pawn_w * cp + P::corr_np_w * cn / 2) / (128 * 32);
    if (ss && !(ss - 1)->move.is_null() && (ss - 1)->moved != NO_PIECE)
        v += int(hist->corr_previous[us][(ss - 1)->moved][(ss - 1)->move.to()]) / 64;
    if (P::corr_more && ss) {
        const CorrKeys k = corr_keys(pos);
        int extra = P::corr_minor_w * hist->corr_minor[us][k.minor] + P::corr_major_w * hist->corr_major[us][k.major]
                  + P::corr_thr_w * hist->corr_thr[us][k.thr];
        if (!(ss - 1)->move.is_null() && (ss - 1)->moved != NO_PIECE)
            for (int j = 2; j <= 7 && j <= ss->ply; j++)
                if (!(ss - j)->move.is_null() && (ss - j)->moved != NO_PIECE)
                    extra += P::corr_cont_w * CORR_CONT_K[j] / 64 *
                             hist->corr_cont[(ss - j)->moved][(ss - j)->move.to()][(ss - 1)->moved][(ss - 1)->move.to()];
        v += extra / (128 * 32);
    }
    return std::clamp(v, -SCORE_TB_WIN + 1, SCORE_TB_WIN - 1);
}

void Worker::update_corr(int diff, int depth, const SearchStack* ss) {
    const Color us = pos.side_to_move();
    const StateInfo& s = pos.state();
    int target = std::clamp(diff * 32, -16000, 16000);
    int w = std::min(16, depth + 1);
    auto upd = [&](i16& e) {
        if (P::corr_inc) {   // incremento com gravidade: com erro residual 0 a entrada fica onde está
            const int b = target * w / 256;
            e = i16(std::clamp(int(e) + b - int(e) * std::abs(b) / 16384, -16000, 16000));
        } else e = i16((int(e) * (256 - w) + target * w) / 256);
    };
    upd(hist->corr_pawn[us][s.pawn_key & 16383]);
    upd(hist->corr_np[us][WHITE][s.nonpawn_key[WHITE] & 16383]);
    upd(hist->corr_np[us][BLACK][s.nonpawn_key[BLACK] & 16383]);
    if (!(ss - 1)->move.is_null() && (ss - 1)->moved != NO_PIECE)
        upd(hist->corr_previous[us][(ss - 1)->moved][(ss - 1)->move.to()]);
    if (P::corr_more) {
        const CorrKeys k = corr_keys(pos);
        upd(hist->corr_minor[us][k.minor]); upd(hist->corr_major[us][k.major]); upd(hist->corr_thr[us][k.thr]);
        if (!(ss - 1)->move.is_null() && (ss - 1)->moved != NO_PIECE)
            for (int j = 2; j <= 7 && j <= ss->ply; j++)
                if (!(ss - j)->move.is_null() && (ss - j)->moved != NO_PIECE)
                    upd(hist->corr_cont[(ss - j)->moved][(ss - j)->move.to()][(ss - 1)->moved][(ss - 1)->move.to()]);
    }
}

void Worker::update_cont(SearchStack* ss, Piece pc, int to, int bonus) {
    for (int k : {1, 2, 4})
        if ((ss - k)->cont && !(ss - k)->move.is_null()) hist_update((*(ss - k)->cont)[pc][to], bonus);
    if (P::cont36) {
        if ((ss - 3)->cont && !(ss - 3)->move.is_null()) hist_update((*(ss - 3)->cont)[pc][to], bonus * 145 / 520);
        if ((ss - 6)->cont && !(ss - 6)->move.is_null()) hist_update((*(ss - 6)->cont)[pc][to], bonus * 209 / 520);
    }
    if (P::pawn_hist_on) hist_update(hist->pawn_hist[pos.state().pawn_key & 1023][pc][to], bonus);
}

void Worker::update_quiets(SearchStack* ss, Move best, const Move* quiets, int nq, int depth, u64 threats) {
    const Color us = pos.side_to_move();
    int bonus = hist_bonus(depth), malus = hist_malus(depth);
    auto qh = [&](Move m) -> i16& { return hist->quiet[us][bool(threats & bb(m.from()))][bool(threats & bb(m.to()))][m.from() * 64 + m.to()]; };
    hist_update(qh(best), bonus);
    update_cont(ss, pos.piece_on(best.from()), best.to(), bonus);
    for (int i = 0; i < nq; i++) {
        if (quiets[i] == best) continue;
        hist_update(qh(quiets[i]), -malus);
        update_cont(ss, pos.piece_on(quiets[i].from()), quiets[i].to(), -malus);
    }
    ss->killer = best;
    if (!(ss - 1)->move.is_null() && (ss - 1)->moved != NO_PIECE)
        hist->counter[(ss - 1)->moved][(ss - 1)->move.to()] = best;
}

int Worker::qsearch(int alpha, int beta, SearchStack* ss, bool pv) {
    nodes++;
    if (time_up()) return 0;
    if (pv && ss->ply > seldepth) seldepth = ss->ply;
    if (pos.is_draw(ss->ply)) return 0;
    const bool in_check = pos.in_check();
    if (ss->ply >= MAX_PLY - 4) return in_check ? 0 : corrected(eval_now());

    TTEntry* tte;
    bool tt_hit = TTABLE.probe(pos.key(), tte);
    int tt_score = tt_hit ? score_from_tt(tte->score, ss->ply) : SCORE_NONE;
    Move tt_move = tt_hit ? Move(tte->move) : Move();
    if (!pv && tt_hit && tt_score != SCORE_NONE &&
        ((tte->bound() == BOUND_LOWER && tt_score >= beta) || (tte->bound() == BOUND_UPPER && tt_score <= alpha) || tte->bound() == BOUND_EXACT))
        return tt_score;

    int best, raw = SCORE_NONE, futility, tt_raw = SCORE_NONE;
    if (in_check) { best = -SCORE_INF; futility = -SCORE_INF; }
    else {
        if (P::tt_r50_fix) { tt_raw = (tt_hit && tte->eval != SCORE_NONE) ? tte->eval : eval_base(); raw = damp50(tt_raw); }
        else { raw = (tt_hit && tte->eval != SCORE_NONE) ? tte->eval : eval_now(); tt_raw = raw; }
        best = corrected(raw);
        if (tt_hit && tt_score != SCORE_NONE &&
            (tte->bound() == BOUND_EXACT || (tte->bound() == BOUND_LOWER && tt_score > best) || (tte->bound() == BOUND_UPPER && tt_score < best)))
            best = tt_score;
        if (best >= beta) {
            if (!tt_hit) TTABLE.store(tte, pos.key(), best, tt_raw, Move(), -3, BOUND_LOWER, false, ss->ply);
            return best;
        }
        if (best > alpha) alpha = best;
        futility = best + P::qs_fut;
    }

    MovePicker mp(pos, *hist, tt_move);
    Move best_move, m;
    int played = 0;
    while (!(m = mp.next()).is_null()) {
        if (!pos.is_legal(m)) continue;
        played++;
        if (!in_check && best > -SCORE_TB_WIN) {
            if (!pos.see_ge(m, 0)) continue;
            if (futility <= alpha && !m.is_promo() && !pos.see_ge(m, 1)) { best = std::max(best, futility); continue; }
        }
        if (in_check && best > -SCORE_TB_WIN && played > 3 && !m.is_capture()) break;
        TTABLE.prefetch(pos.key_after(m));
        ss->move = m; ss->moved = pos.piece_on(m.from());
        ss->cont = &hist->cont[ss->moved][m.to()];
        pos.make_move(m);
        nn.invalidate(pos.stack_size());
        int v = -qsearch(-beta, -alpha, ss + 1, pv);
        pos.unmake_move(m);
        if (STOP.load(std::memory_order_relaxed)) return 0;
        if (v > best) {
            best = v;
            if (v > alpha) {
                best_move = m;
                if (v >= beta) break;
                alpha = v;
            }
        }
    }
    if (in_check && best == -SCORE_INF) return -SCORE_MATE + ss->ply;
    TTABLE.store(tte, pos.key(), best, tt_raw, best_move, 0,
                 best >= beta ? BOUND_LOWER : BOUND_UPPER, pv, ss->ply);
    return best;
}

int Worker::search(int alpha, int beta, int depth, bool cutnode, SearchStack* ss, bool pv) {
    const bool root = ss->ply == 0;
    if (depth <= 0) return qsearch(alpha, beta, ss, pv);
    nodes++;
    if (time_up()) return 0;
    if (pv && ss->ply > seldepth) seldepth = ss->ply;
    ss->pv_len = 0;
    ss->reduction = 0;

    const bool in_check = pos.in_check();
    ss->in_check = in_check;
    if (!root) {
        if (pos.is_draw(ss->ply)) return 0;
        if (ss->ply >= MAX_PLY - 4) return in_check ? 0 : corrected(eval_now());
        alpha = std::max(alpha, -SCORE_MATE + ss->ply);
        beta = std::min(beta, SCORE_MATE - ss->ply - 1);
        if (alpha >= beta) return alpha;
    }
    const Move excluded = ss->excluded;
    (ss + 1)->killer = Move();
    (ss + 1)->excluded = Move();
    (ss + 1)->cutoffs = 0;

    TTEntry* tte;
    bool tt_hit = excluded.is_null() && TTABLE.probe(pos.key(), tte);
    if (!excluded.is_null()) TTABLE.probe(pos.key() ^ 0x9e3779b97f4a7c15ULL, tte), tt_hit = false;
    int tt_score = tt_hit ? score_from_tt(tte->score, ss->ply) : SCORE_NONE;
    Move tt_move = tt_hit ? Move(tte->move) : (root ? ss->pv[0] : Move());
    int tt_depth = tt_hit ? tte->depth() : -10;
    Bound tt_bound = tt_hit ? tte->bound() : BOUND_NONE;
    ss->tt_pv = excluded.is_null() ? (pv || (tt_hit && tte->pv())) : ss->tt_pv;

    if (!pv && tt_hit && tt_depth >= depth && tt_score != SCORE_NONE &&
        ((tt_bound == BOUND_LOWER && tt_score >= beta) || (tt_bound == BOUND_UPPER && tt_score <= alpha) || tt_bound == BOUND_EXACT) &&
        (!P::tt_cut_par || ((cutnode == (tt_score >= beta) || depth > 4) && pos.state().rule50 < 96))) {
        if (P::tt_cut_malus && tt_score >= beta && !tt_move.is_null() && !tt_move.is_capture() && !tt_move.is_promo() &&
            !root && (ss - 1)->qh && (ss - 1)->played < 4 && (ss - 2)->cont && (ss - 1)->moved != NO_PIECE)
            hist_update((*(ss - 2)->cont)[(ss - 1)->moved][(ss - 1)->move.to()], -hist_malus(depth));
        return tt_score;
    }

    // tabelas de finais (ganha/empata/perde, só com a contagem dos 50 lances a zero)
    if (!root && excluded.is_null() && TB::largest() && popcount(pos.pieces()) <= TB::largest()) {
        int wdl;
        if (TB::probe_wdl(pos, wdl)) {
            int v = wdl >= 2 ? SCORE_MATE_IN_MAX - 1 - ss->ply : (wdl <= -2 ? -SCORE_MATE_IN_MAX + 1 + ss->ply : wdl);
            Bound b = wdl >= 2 ? BOUND_LOWER : (wdl <= -2 ? BOUND_UPPER : BOUND_EXACT);
            if (b == BOUND_EXACT || (b == BOUND_LOWER && v >= beta) || (b == BOUND_UPPER && v <= alpha)) {
                TTABLE.store(tte, pos.key(), v, SCORE_NONE, Move(), std::min(depth + 6, MAX_PLY - 1), b, ss->tt_pv, ss->ply);
                return v;
            }
        }
    }

    // avaliação estática (corrigida pela história de correcção e afinada pela nota da TT)
    EvalContext evaluation;
    int& raw = evaluation.uncorrected;
    int tt_raw = SCORE_NONE;   // o que vai para a TT: igual a raw, ou a nota antes da regra50 com tt_r50_fix
    int eval;
    if (in_check) { eval = ss->static_eval = SCORE_NONE; }
    else if (!excluded.is_null()) { eval = ss->static_eval; raw = eval; tt_raw = raw; }
    else {
        if (P::tt_r50_fix) { tt_raw = (tt_hit && tte->eval != SCORE_NONE) ? tte->eval : eval_base(); raw = damp50(tt_raw); }
        else { raw = (tt_hit && tte->eval != SCORE_NONE) ? tte->eval : eval_now(); tt_raw = raw; }
        eval = ss->static_eval = corrected(raw, ss);
        evaluation.corrected = eval;
        evaluation.refine(tt_hit ? tt_score : SCORE_NONE, tt_bound);
        eval = evaluation.estimate;
        if (!tt_hit) TTABLE.store(tte, pos.key(), SCORE_NONE, tt_raw, Move(), -3, BOUND_NONE, ss->tt_pv, ss->ply);
    }
    const bool improving = !in_check && ss->ply >= 2 &&
        (((ss - 2)->static_eval != SCORE_NONE && ss->static_eval > (ss - 2)->static_eval) ||
         ((ss - 2)->static_eval == SCORE_NONE && ss->ply >= 4 && (ss - 4)->static_eval != SCORE_NONE && ss->static_eval > (ss - 4)->static_eval));

    // Salto da nota entre o lance calmo do adversário e agora: castiga/premeia esse calmo (SF: evalDiff).
    if (P::eval_hist_on && !in_check && excluded.is_null() && ss->ply >= 1 && (ss - 1)->qh &&
        (ss - 1)->static_eval != SCORE_NONE && ss->static_eval != SCORE_NONE) {
        const int diff = std::clamp(-((ss - 1)->static_eval + ss->static_eval), -189, 194) + 60;
        hist_update(*(ss - 1)->qh, diff * P::eval_hist_mult);
    }

    // Hindsight (Stormphrax 8.0.0): o pai reduziu este lance >= 2 e a avaliação não piorou: pesquisa menos um nível.
    if (P::hindsight_on && !root && !in_check && excluded.is_null() && depth >= 2 && (ss - 1)->reduction >= 2 &&
        (ss - 1)->static_eval != SCORE_NONE && ss->static_eval != SCORE_NONE &&
        ss->static_eval + (ss - 1)->static_eval >= P::hindsight_margin)
        depth--;

    // O estático corrigido continua separado da estimativa afinada pela TT.
    // Nó excluído/xeque não fornecem uma nova medição de erro da avaliação.
    if (in_check || !excluded.is_null()) {
        evaluation.corrected = ss->static_eval;
        evaluation.estimate = eval;
    }
    const SearchContext context{evaluation, root, pv, cutnode, in_check,
                                !excluded.is_null(), improving};

    if (context.can_prune_node()) {
        // razoring
        if (depth <= P::razor_depth && eval + P::razor_margin * depth < alpha) {
            int v = qsearch(alpha - 1, alpha, ss, false);
            if (v < alpha && std::abs(v) < SCORE_TB_WIN) return v;
        }
        // poda de futilidade inversa
        if (P::rfp_sf) {
            // Stockfish passo 9: só fora de ttPv e sem lance TT calmo; profundidade até rfp_sf_depth.
            if (!ss->tt_pv && depth < P::rfp_sf_depth && eval >= beta && eval < SCORE_TB_WIN && beta > -SCORE_TB_WIN &&
                (tt_move.is_null() || tt_move.is_capture())) {
                const int mult = std::min(P::rfp_sf_m0 + P::rfp_sf_m1 * depth, P::rfp_sf_mmax) - P::rfp_sf_nohit * !tt_hit;
                const int margin = mult * depth - P::rfp_sf_impr * int(improving) * mult / 1024;
                const int node_reserve = P::gear_on ? context.eval.reserve(std::max(margin, 0)) : 0;
                if (eval - margin - node_reserve >= beta) return (661 * beta + 363 * eval) / 1024;
            }
        } else {
            const int rfp_margin = (improving ? P::rfp_impr : P::rfp_margin) * depth + P::rfp_quad * depth * depth / 8;
            const int node_reserve = P::gear_on ? context.eval.reserve(rfp_margin) : 0;
            if (depth <= P::rfp_depth && eval < SCORE_TB_WIN && eval - rfp_margin - node_reserve >= beta)
                return (eval + beta) / 2;
        }
        // lance nulo
        const bool nmp_ok = P::nmp_sf
            ? (cutnode && ss->static_eval != SCORE_NONE &&
               ss->static_eval >= beta - P::nmp_sf_dm * depth - P::nmp_sf_im * int(improving) + P::nmp_sf_base)
            : (depth >= P::nmp_min_depth && eval >= beta && ss->static_eval >= beta);
        if (nmp_ok && !(ss - 1)->move.is_null() &&
            ss->ply >= nmp_min_ply && pos.has_non_pawns(pos.side_to_move()) && beta > -SCORE_TB_WIN) {
            int R = P::nmp_sf
                ? P::nmp_sf_r0 + depth / 3 + std::max((ss->static_eval - beta) / P::nmp_sf_ediv, 0)
                : P::nmp_base + depth / P::nmp_div + std::min((eval - beta) / P::nmp_eval_div, P::nmp_eval_max);
            ss->move = Move(); ss->moved = NO_PIECE; ss->cont = nullptr; ss->qh = nullptr;
            ss->reduction = 0;
            pos.make_null();
            nn.invalidate(pos.stack_size());
            int v = -search(-beta, -beta + 1, depth - R, !cutnode, ss + 1, false);
            pos.unmake_null();
            if (STOP.load(std::memory_order_relaxed)) return 0;
            if (v >= beta) {
                if (v >= SCORE_TB_WIN) v = beta;
                if (depth < P::nmp_verify_depth || nmp_min_ply) return v;
                nmp_min_ply = ss->ply + 3 * (depth - R) / 4;
                int w = search(beta - 1, beta, depth - R, false, ss, false);
                nmp_min_ply = 0;
                if (w >= beta) return v;
            }
        }
        // ProbCut
        int pbeta = beta + P::probcut_margin;
        if (depth >= P::probcut_depth && std::abs(beta) < SCORE_TB_WIN &&
            !(tt_hit && tt_depth >= depth - 3 && tt_score != SCORE_NONE && tt_score < pbeta)) {
            MovePicker mp(pos, *hist, tt_move.is_capture() ? tt_move : Move());
            Move m;
            while (!(m = mp.next()).is_null()) {
                if (!m.is_capture() || !pos.is_legal(m) || !pos.see_ge(m, pbeta - ss->static_eval)) continue;
                ss->move = m; ss->moved = pos.piece_on(m.from()); ss->cont = &hist->cont[ss->moved][m.to()]; ss->qh = nullptr;
                pos.make_move(m);
                nn.invalidate(pos.stack_size());
                int v = -qsearch(-pbeta, -pbeta + 1, ss + 1, false);
                if (v >= pbeta) v = -search(-pbeta, -pbeta + 1, depth - 4, !cutnode, ss + 1, false);
                pos.unmake_move(m);
                if (STOP.load(std::memory_order_relaxed)) return 0;
                if (v >= pbeta) {
                    TTABLE.store(tte, pos.key(), v, tt_raw, m, depth - 3, BOUND_LOWER, ss->tt_pv, ss->ply);
                    return v;
                }
            }
        }
    }
    // redução sem lance da TT
    if (P::iir_wide) {
        if (depth >= P::iir_depth && !in_check && excluded.is_null() &&
            (tt_move.is_null() || tt_depth <= depth - 5)) depth--;
    } else if (tt_move.is_null() && depth >= P::iir_depth && (pv || cutnode)) depth--;

    // [3] e [4] (3 e 6 lances atrás) só com cont36; a selecção lê os cinco.
    const ContHist* conth[5] = {(ss - 1)->cont, (ss - 2)->cont, (ss - 4)->cont,
                                P::cont36 ? (ss - 3)->cont : nullptr, P::cont36 ? (ss - 6)->cont : nullptr};
    Move counter = ((ss - 1)->moved != NO_PIECE && !(ss - 1)->move.is_null()) ? hist->counter[(ss - 1)->moved][(ss - 1)->move.to()] : Move();
    MovePicker mp(pos, *hist, tt_move, ss->killer, counter, conth);

    Move quiets[64], noisies[32];
    int nq = 0, nn_ = 0, played = 0;
    int best = -SCORE_INF;
    Move best_move;
    u64 threats = 0; bool threats_done = false;
    const Color us = pos.side_to_move();
    // Alívio de LMR (Coda): peças nossas sob ataque de peão e casas da zona do rei atacadas.
    int lmr_relief = 0;
    if (P::lmr_thr_on && !in_check) {
        const Color them = ~us;
        const u64 mine = pos.pieces(us) & ~pos.pieces(us, PAWN) & ~pos.pieces(us, KING);
        const int ksq = pos.king_sq(us);
        const u64 zone = KING_ATT[ksq] | bb(ksq);
        const int attacked = popcount(pawn_attacks_bb(them, pos.pieces(them, PAWN)) & mine);
        const int pressure = popcount(pos.attacks_by(them) & zone);
        lmr_relief = std::min((attacked * P::lmr_thr_k + pressure * P::lmr_kp_k + 50) / 100, int(P::lmr_thr_max));
    }
    const Position::CheckInfo check_info = pos.check_info();
    Move m;
    while (!(m = mp.next()).is_null()) {
        if (m == excluded || !pos.is_legal(m)) continue;
        const bool quiet = !m.is_capture() && !m.is_promo();
        const bool disc = mp.last_discovers;
        const bool check = pos.gives_check(m, check_info);
        const Piece pc = pos.piece_on(m.from());
        played++;
        int hscore = 0;
        i16* qh_ptr = nullptr;
        if (quiet) {
            if (!threats_done) { threats = enemy_threats(pos); threats_done = true; }
            qh_ptr = &hist->quiet[us][bool(threats & bb(m.from()))][bool(threats & bb(m.to()))][m.from() * 64 + m.to()];
            hscore = *qh_ptr;
            for (int k = 0; k < 3; k++) if (conth[k]) hscore += (*conth[k])[pc][m.to()];
        }
        int r = LMR[std::min(depth, 63)][std::min(played, 63)];
        // A mesma protecção informa a profundidade prevista pela futilidade
        // e a pesquisa reduzida realmente executada.
        const int protect_eval = P::gear_on && quiet && !root && !pv && !in_check && !check && !disc &&
                                 popcount(pos.pieces()) >= 14 && context.eval.correction_size() >= P::fut_mult;
        MoveSearchPlan plan = MoveSearchPlan::make({depth, played, r, hscore, (ss + 1)->cutoffs,
            root, pv, cutnode, improving, ss->tt_pv, quiet, check, disc, tt_move.is_capture(), bool(protect_eval), quiet ? lmr_relief : 0});

        if (context.can_prune_moves(best, P::prune_pawn_end || pos.has_non_pawns(us))) {
            if (quiet && !check && !disc) {
                if (P::links_trace && plan.pruning_depth(true) != plan.pruning_depth(false)) {
                    plan_counters.differing_depths++;
                    plan_counters.protected_differing_depths += protect_eval;
                }
                auto decision = plan.prune_quiet({depth, played, hscore, alpha, context.eval.corrected,
                    context.eval.correction_size(), improving, in_check, ss->static_eval != SCORE_NONE,
                    bool(P::gear_on), bool(P::links_on)}, [&](int threshold) { return pos.see_ge(m, threshold); });
                if (decision.discard()) {
                    if (P::links_trace && protect_eval) {
                        plan_counters.protected_lmp += decision.reason == QuietCut::LateMoves;
                        plan_counters.protected_history += decision.reason == QuietCut::History;
                        plan_counters.protected_see += decision.reason == QuietCut::Exchange;
                    }
                    if (decision.finish_quiets()) mp.skip_quiets = true;
                    continue;
                }
            } else if (!quiet) {
                if (P::fut_noisy && mp.stage == MovePicker::BAD_NOISY && !in_check && depth <= P::fut_noisy_depth &&
                    ss->static_eval != SCORE_NONE && alpha < SCORE_TB_WIN &&
                    ss->static_eval + P::fut_noisy_base + P::fut_noisy_mult * depth <= alpha) {
                    best = std::max(best, ss->static_eval + P::fut_noisy_base + P::fut_noisy_mult * depth);
                    break;
                }
                if (!pos.see_ge(m, -P::see_noisy * depth)) continue;
            }
        }

        // extensões
        int ext = 0;
        if (!root && depth >= P::se_depth && m == tt_move && excluded.is_null() && tt_depth >= depth - 3 &&
            (tt_bound & BOUND_LOWER) && tt_score != SCORE_NONE && std::abs(tt_score) < SCORE_TB_WIN) {
            int sbeta = tt_score - P::se_margin * depth / 8;
            ss->excluded = m;
            ss->reduction = 0;
            int v = search(sbeta - 1, sbeta, (depth - 1) / 2, cutnode, ss, false);
            ss->excluded = Move();
            if (STOP.load(std::memory_order_relaxed)) return 0;
            if (v < sbeta) ext = (!pv && v < sbeta - P::se_double) ? 2 : 1;
            else if (sbeta >= beta) return sbeta;          // vários lances cortam: corta já
            else if (P::se_neg3 && (tt_score >= beta || cutnode)) ext = -3;
            else if (tt_score >= beta) ext = P::se_neg2 ? -2 + int(pv) : -1;
            else if (cutnode) ext = -1;
        } else if (check) ext = 1;

        TTABLE.prefetch(pos.key_after(m));
        ss->move = m; ss->moved = pc; ss->cont = &hist->cont[pc][m.to()];
        ss->qh = qh_ptr; ss->played = played;
        u64 nodes_before = nodes;
        pos.make_move(m);
        nn.invalidate(pos.stack_size());
        int new_depth = depth - 1 + ext;
        plan.refresh_child_cutoffs((ss + 1)->cutoffs);
        plan.set_extension(ext, depth);
        ss->reduction = plan.reduced_search ? plan.nominal_depth - plan.reduced_depth : 0;
        int v;
        bool confirmed = false;
        if (plan.reduced_search) {
            if (P::links_trace) plan_counters.reduced_searches++;
            v = -search(-alpha - 1, -alpha, plan.reduced_depth, true, ss + 1, false);
            if (plan.needs_confirmation(v, alpha)) {
                confirmed = true;
                if (P::links_trace) plan_counters.confirmations++;
                int confirm_depth = plan.nominal_depth;
                if (P::dds_on)
                    confirm_depth += (v > best + P::dd_base + P::dd_depth * confirm_depth / 64)
                                   - (v < best + P::ds_margin);
                v = -search(-alpha - 1, -alpha, confirm_depth, !cutnode, ss + 1, false);
            }
        } else if (!pv || played > 1) {
            v = -search(-alpha - 1, -alpha, new_depth, !cutnode, ss + 1, false);
        } else v = 0;
        if (pv && (played == 1 || v > alpha)) {
            (ss + 1)->pv_len = 0;
            v = -search(-beta, -alpha, new_depth, false, ss + 1, true);
        }
        pos.unmake_move(m);
        if (P::cont_lmr_on && confirmed && quiet && !STOP.load(std::memory_order_relaxed)) {
            if (v <= alpha) update_cont(ss, pc, m.to(), -hist_malus(depth));
            else if (v >= beta) update_cont(ss, pc, m.to(), hist_bonus(depth));
        }
        if (root) {
            if (P::gear_on) root_budget.account(m, nodes - nodes_before);
            else root_move_nodes[m.v & 4095] += nodes - nodes_before;
        }
        if (STOP.load(std::memory_order_relaxed)) return 0;

        if (v > best) {
            best = v;
            if (v > alpha) {
                best_move = m;
                if (pv) {
                    ss->pv[0] = m;
                    for (int i = 0; i < (ss + 1)->pv_len; i++) ss->pv[i + 1] = (ss + 1)->pv[i];
                    ss->pv_len = (ss + 1)->pv_len + 1;
                }
                if (v >= beta) {
                    ss->cutoffs++;
                    int bonus = hist_bonus(depth), malus = hist_malus(depth);
                    if (quiet) {
                        if (!threats_done) { threats = enemy_threats(pos); threats_done = true; }
                        update_quiets(ss, m, quiets, nq, depth, threats);
                    } else if (m.is_capture()) {
                        PieceType cap = m.is_ep() ? PAWN : type_of(pos.piece_on(m.to()));
                        if (cap != KING) hist_update(hist->capture[pc][m.to()][cap], bonus);
                    }
                    for (int i = 0; i < nn_; i++) {
                        Move x = noisies[i];
                        PieceType cap = x.is_ep() ? PAWN : (pos.piece_on(x.to()) == NO_PIECE ? NO_PIECE_TYPE : type_of(pos.piece_on(x.to())));
                        if (cap != NO_PIECE_TYPE && cap != KING) hist_update(hist->capture[pos.piece_on(x.from())][x.to()][cap], -malus);
                    }
                    break;
                }
                alpha = v;
            }
        }
        if (m != best_move) {
            if (quiet && nq < 64) quiets[nq++] = m;
            else if (!quiet && nn_ < 32) noisies[nn_++] = m;
        }
    }

    if (played == 0) return !excluded.is_null() ? alpha : (in_check ? -SCORE_MATE + ss->ply : 0);

    Bound bound = best >= beta ? BOUND_LOWER : (pv && !best_move.is_null() ? BOUND_EXACT : BOUND_UPPER);
    if (!in_check && excluded.is_null() && (best_move.is_null() || (!best_move.is_capture() && !best_move.is_promo())) &&
        !(bound == BOUND_LOWER && best <= ss->static_eval) && !(bound == BOUND_UPPER && best >= ss->static_eval) &&
        std::abs(best) < SCORE_TB_WIN)
        update_corr(best - ss->static_eval, depth, ss);
    if (excluded.is_null())
        TTABLE.store(tte, pos.key(), best, tt_raw, best_move, depth, bound, ss->tt_pv, ss->ply);
    return best;
}

SearchResult Worker::go(Position& root_pos, const Limits& l, bool report) {
    pos = root_pos;
    lim = l;
    start = std::chrono::steady_clock::now();
    nodes = 0; seldepth = 0; nmp_min_ply = 0;
    plan_counters = MovePlanCounters{};
    nn.reset();
    std::fill(std::begin(root_move_nodes), std::end(root_move_nodes), 0);
    TTABLE.new_search();

    // tempo
    const Color us = pos.side_to_move();
    soft_ms = hard_ms = 0;
    if (lim.movetime) soft_ms = hard_ms = std::max<i64>(1, lim.movetime - 10);
    else if (lim.time[us] >= 0 && !lim.infinite) {
        i64 overhead = MOVE_OVERHEAD;
        i64 avail = std::max<i64>(1, lim.time[us] - overhead);
        i64 base = lim.movestogo > 0 ? avail / (lim.movestogo + 1) : avail / P::tm_base_div;
        base += lim.inc[us] * P::tm_inc_pct / 100;
        base = std::min(base, avail * 3 / 4);
        soft_ms = std::max<i64>(1, base * P::tm_soft_pct / 100);
        hard_ms = std::max<i64>(1, std::min(base * P::tm_hard_pct / 100, avail * 3 / 4));
    }

    SearchStack* ss = stack_storage + 6;
    for (int i = 0; i < MAX_PLY + 16; i++) stack_storage[i] = SearchStack();
    for (int i = 0; i < MAX_PLY + 8; i++) (ss + i)->ply = i;

    MoveList legal;
    generate_legal(pos, legal);
    if (P::gear_on) {
        root_budget.configure(lim, us, MOVE_OVERHEAD, legal);
        soft_ms = root_budget.soft_ms; hard_ms = root_budget.hard_ms;
    }
    SearchResult res{legal.size() ? legal.m[0] : Move(), 0, 0, 0};
    if (!legal.size()) return res;
    // na raiz, com tabela: joga o lance óptimo (distância ao zero, com a regra dos 50 lances)
    {
        Move tbm; int wdl;
        if (TB::probe_root(pos, tbm, wdl)) {
            res.best = tbm;
            res.score = wdl >= 2 ? SCORE_MATE_IN_MAX - 1 : (wdl <= -2 ? -SCORE_MATE_IN_MAX + 1 : 0);
            res.depth = 1;
            if (report && !silent) { printf("info depth 1 score cp %d nodes 0 time 0 string tabela wdl %d pv %s\n", res.score, wdl, pos.move_to_uci(tbm).c_str()); fflush(stdout); }
            return res;
        }
    }

    int prev = 0;
    Move last_best;
    double changes = 0;   // mudanças recentes do melhor lance (decaem para metade por iteração)
    for (int depth = 1; depth <= lim.depth; depth++) {
        if (P::gear_on) root_budget.begin_iteration(nodes);
        seldepth = 0;
        int delta = P::asp_delta, alpha = -SCORE_INF, beta = SCORE_INF;
        if (depth >= P::asp_min_depth) { alpha = std::max(prev - delta, -SCORE_INF); beta = std::min(prev + delta, SCORE_INF); }
        int v;
        int d = depth;
        for (;;) {
            v = search(alpha, beta, d, false, ss, true);
            if (STOP.load(std::memory_order_relaxed)) break;
            if (v <= alpha) { beta = (alpha + beta) / 2; alpha = std::max(v - delta, -SCORE_INF); d = depth; }
            else if (v >= beta) { beta = std::min(v + delta, SCORE_INF); if (std::abs(v) < SCORE_TB_WIN) d = std::max(d - 1, depth - 3); }
            else break;
            delta += delta / 2;
        }
        if (STOP.load(std::memory_order_relaxed) && depth > 1) break;
        int drop = depth > 1 ? prev - v : 0;
        prev = v;
        if (ss->pv_len > 0) res.best = ss->pv[0];
        changes /= 2;
        if (depth > 1 && res.best != last_best) changes += 1;
        last_best = res.best;
        res.score = v; res.depth = depth; res.nodes = nodes;
        if (report && !silent) {
            i64 ms = elapsed_ms(start);
            char sc[32];
            if (std::abs(v) >= SCORE_MATE_IN_MAX) snprintf(sc, sizeof sc, "mate %d", v > 0 ? (SCORE_MATE - v + 1) / 2 : -(SCORE_MATE + v) / 2);
            else snprintf(sc, sizeof sc, "cp %d", v);
            printf("info depth %d seldepth %d score %s nodes %llu nps %llu hashfull %d time %lld pv", depth, seldepth, sc,
                   (unsigned long long)nodes, (unsigned long long)(nodes * 1000 / std::max<i64>(ms, 1)), TTABLE.hashfull(), (long long)ms);
            Position tmp = pos;
            for (int i = 0; i < ss->pv_len; i++) printf(" %s", tmp.move_to_uci(ss->pv[i]).c_str());
            printf("\n");
            fflush(stdout);
        }
        if (std::abs(v) >= SCORE_MATE_IN_MAX && depth > 8 && !lim.infinite && lim.depth >= MAX_PLY - 10 && !lim.nodes) {
            if (soft_ms) break;
        }
        // gestão de tempo por fracção de nós no melhor lance
        if (P::gear_on) {
            if (!STOP.load(std::memory_order_relaxed) && root_budget.complete(res.best, v, nodes, elapsed_ms(start))) break;
        } else if (soft_ms && !lim.movetime) {
            double frac = nodes ? double(root_move_nodes[res.best.v & 4095]) / double(nodes) : 0.5;
            double scale = (P::tm_node_base / 100.0 - frac) * (P::tm_node_scale / 100.0);
            // momento crítico: a nota caiu face à iteração anterior, ou o melhor lance anda a mudar
            double fall = 1.0 + std::max(0, drop) * P::tm_fall_k / 10000.0;
            fall = std::min(fall, P::tm_fall_max / 100.0);
            double instab = 1.0 + changes * P::tm_instab / 100.0;
            if (elapsed_ms(start) >= i64(soft_ms * std::max(0.4, scale) * fall * instab)) break;
        }
    }
    res.nodes = nodes;
    if (P::links_trace) {
        fprintf(stderr, "PLAN differing_depths=%llu protected_differing_depths=%llu protected_lmp=%llu protected_history=%llu protected_see=%llu reduced_searches=%llu confirmations=%llu\n",
            plan_counters.differing_depths, plan_counters.protected_differing_depths,
            plan_counters.protected_lmp, plan_counters.protected_history, plan_counters.protected_see,
            plan_counters.reduced_searches, plan_counters.confirmations);
        fflush(stderr);
    }
    return res;
}
