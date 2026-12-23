#pragma once
#include "params.h"
#include <algorithm>

// Um plano por lance, antes dos cortes. Dados já disponíveis no nó;
// não calcula uma avaliação nova, ataques novos ou uma pesquisa auxiliar.
struct MoveEvidence {
    int depth, played, table_reduction, history, child_cutoffs;
    bool root, pv, cutnode, improving, tt_pv;
    bool quiet, check, discovery, tt_capture, eval_protection;
    int relief = 0;   // alívio de redução por ameaças/pressão no rei (0 = desligado)
};

enum class QuietCut { None, LateMoves, Futility, History, Exchange };
struct QuietDecision {
    QuietCut reason = QuietCut::None;
    bool discard() const { return reason != QuietCut::None; }
    bool finish_quiets() const { return reason == QuietCut::LateMoves || reason == QuietCut::Futility; }
};
struct QuietPruningEvidence {
    int depth, played, history, alpha, corrected_eval, correction_size;
    bool improving, in_check, has_static_eval, gear, linked;
};

struct MoveSearchPlan {
    bool reduced_search;
    bool child_cutoff_bonus, eval_protection;
    int reduction, nominal_depth, reduced_depth;
    // Referência explicitamente separada até medir o desacordo entre as
    // duas políticas. Não chamar profundidade executada a esta aproximação.
    int legacy_pruning_depth, unprotected_pruning_depth;

    static MoveSearchPlan make(const MoveEvidence& e) {
        MoveSearchPlan p;
        p.reduced_search = e.depth >= 2 &&
            e.played > 1 + (e.pv ? 1 : 0) + e.root && (e.quiet || !e.tt_pv);
        p.reduction = e.table_reduction + !e.pv + e.cutnode - e.improving - e.tt_pv
                    - e.check - e.discovery + P::lmr_cut_bump * e.cutnode;
        p.reduction -= e.quiet ? e.history / P::lmr_hist_div : 1;
        p.reduction += e.tt_capture && e.quiet;
        p.child_cutoff_bonus = e.child_cutoffs > 2;
        p.reduction += p.child_cutoff_bonus;
        p.reduction -= e.eval_protection;
        p.reduction -= e.relief;
        p.eval_protection = e.eval_protection;
        p.unprotected_pruning_depth = std::max(0, e.depth - 1 - e.table_reduction
                                              + e.history / P::lmr_hist_div);
        p.legacy_pruning_depth = std::max(0, e.depth - 1 - e.table_reduction
                                       + e.history / P::lmr_hist_div + e.eval_protection);
        p.set_extension(0, e.depth);
        return p;
    }
    void set_extension(int extension, int depth) {
        nominal_depth = depth - 1 + extension;
        reduced_depth = reduced_search
            ? std::clamp(nominal_depth - reduction, 1, nominal_depth + 1)
            : nominal_depth;
    }
    // A busca singular pode actualizar o estado do filho entre o planeamento
    // e a execução. Conservar essa evidência tardia e tornar a mudança explícita.
    void refresh_child_cutoffs(int cutoffs) {
        bool current = cutoffs > 2;
        reduction += int(current) - int(child_cutoff_bonus);
        child_cutoff_bonus = current;
    }
    int pruning_depth(bool linked) const {
        return linked ? std::max(0, reduced_depth) : legacy_pruning_depth;
    }
    bool needs_confirmation(int score, int alpha) const {
        return reduced_search && score > alpha && reduced_depth < nominal_depth;
    }
    // Uma só sequência decide o destino do lance. O SEE é pedido apenas se
    // os atalhos anteriores não o descartaram. Proteger a redução não equivale
    // a autorizar o lance a ignorar todos os outros critérios de descarte.
    template<class See> QuietDecision prune_quiet(const QuietPruningEvidence& e, See see) const {
        if (e.played >= (P::lmp_base + e.depth * e.depth) / (e.improving ? 1 : 2))
            return {QuietCut::LateMoves};
        const int d = pruning_depth(e.linked && eval_protection);
        const int covered = (d - unprotected_pruning_depth) * P::fut_mult;
        const int reserve = e.gear ? std::max(0,
            std::min(e.correction_size, P::fut_mult * std::max(1, unprotected_pruning_depth)) - covered) : 0;
        if (!e.in_check && d <= P::fut_depth && e.has_static_eval &&
            e.corrected_eval + P::fut_base + P::fut_mult * d + reserve <= e.alpha)
            return {QuietCut::Futility};
        if (e.depth <= P::hist_prune_depth && e.history < -P::hist_prune * e.depth)
            return {QuietCut::History};
        if (!see(-P::see_quiet * d * d)) return {QuietCut::Exchange};
        return {};
    }
};

struct MovePlanCounters {
    unsigned long long differing_depths = 0, protected_differing_depths = 0;
    unsigned long long protected_lmp = 0, protected_history = 0, protected_see = 0;
    unsigned long long reduced_searches = 0, confirmations = 0;
};
