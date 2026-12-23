#pragma once
#include "params.h"
#include "movegen.h"
#include "tt.h"
#include <algorithm>
#include <cmath>

struct Limits {
    i64 time[2] = {-1, -1}, inc[2] = {0, 0};
    int movestogo = 0, depth = MAX_PLY - 10;
    u64 nodes = 0;
    i64 movetime = 0;
    bool infinite = false;
};

// Estado por Worker. Só complete() incorpora evidência de uma janela fechada.
class RootBudget {
public:
    i64 soft_ms = 0, hard_ms = 0;
    void configure(const Limits& lim, Color us, int overhead, const MoveList& legal) {
        soft_ms = hard_ms = 0;
        fixed = lim.movetime > 0;
        if (fixed) soft_ms = hard_ms = std::max<i64>(1, lim.movetime - overhead);
        else if (lim.time[us] >= 0 && !lim.infinite) {
            const i64 available = std::max<i64>(1, lim.time[us] - overhead);
            i64 base = lim.movestogo > 0 ? available / (i64(lim.movestogo) + 1) : available / P::tm_base_div;
            base += lim.inc[us] * P::tm_inc_pct / 100;
            base = std::min(base, available * 3 / 4);
            soft_ms = std::max<i64>(1, base * P::tm_soft_pct / 100);
            hard_ms = std::max<i64>(1, std::min(base * P::tm_hard_pct / 100, available * 3 / 4));
        }
        count = legal.size();
        for (int i = 0; i < count; i++) moves[i] = legal.m[i];
        std::fill(effort, effort + count, 0);
        iteration_start = 0;
        previous = Move(); changes = 0; have_previous = false; stability = 0; iters = 0; have_avg = false;
    }
    void begin_iteration(u64 nodes) {
        iteration_start = nodes;
        std::fill(effort, effort + count, 0);
    }
    void account(Move move, u64 nodes) {
        // Identidade completa: promoções diferentes não partilham o esforço.
        for (int i = 0; i < count; i++) if (moves[i] == move) { effort[i] += nodes; return; }
    }
    bool hard_expired(i64 elapsed) const { return hard_ms > 0 && elapsed >= hard_ms; }
    u64 effort_of(Move move) const {
        for (int i = 0; i < count; i++) if (moves[i] == move) return effort[i];
        return 0;
    }
    bool complete(Move best, int score, u64 nodes, i64 elapsed) {
        if (best.is_null() || score == SCORE_NONE) return false;
        int drop = have_previous ? std::max(0, previous_score - score) : 0;
        changes = changes / 2 + (have_previous && best != previous ? 1.0 : 0.0);
        stability = (have_previous && best == previous) ? stability + 1 : 1;
        iters++;
        previous = best; previous_score = score; have_previous = true;
        if (!soft_ms || fixed) return false;
        u64 best_effort = effort_of(best);
        u64 spent = nodes - iteration_start;
        double fraction = spent ? std::clamp(double(best_effort) / double(spent), 0.0, 1.0) : 0.5;
        double scale = std::max(0.4, (P::tm_node_base / 100.0 - fraction) * P::tm_node_scale / 100.0);
        double fall = std::min(1.0 + drop * P::tm_fall_k / 10000.0, P::tm_fall_max / 100.0);
        double instability = 1.0 + changes * P::tm_instab / 100.0;
        // Queda e mudança do melhor lance podem descrever a mesma dificuldade.
        // O sinal mais forte aumenta o orçamento uma vez, em vez do produto.
        i64 target = std::max<i64>(1, i64(soft_ms * scale * std::max(fall, instability)));
        if (P::tm_sp_on) {
            // Stormphrax 8.0.0 (limit.cpp): estabilidade do melhor lance (a partir da iteração 6) e tendência da nota contra a sua média móvel.
            double sc = scale;
            if (iters >= 6) sc *= std::min(2.36, 0.78 + 8.59 * std::pow(double(stability) + 0.9, -2.57));
            if (have_avg) {
                const double change = double(score - avg_score) / 4.94;
                const double inv = change * 0.36 / (std::abs(change) + 0.94) * (change > 0 ? 0.94 : 1.1);
                sc *= std::clamp(1.0 - inv, 0.63, 2.48);
                avg_score += (score - avg_score) / 8.0;
            } else { avg_score = score; have_avg = true; }
            target = std::max<i64>(1, i64(soft_ms * sc));
        }
        return elapsed >= std::min(target, hard_ms);
    }
private:
    Move moves[MAX_MOVES], previous;
    u64 effort[MAX_MOVES], iteration_start = 0;
    int count = 0, previous_score = 0, stability = 0, iters = 0;
    double avg_score = 0; bool have_avg = false;
    bool fixed = false, have_previous = false;
    double changes = 0;
};
