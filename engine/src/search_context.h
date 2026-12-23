#pragma once
#include "tt.h"
#include <algorithm>
#include <cstdlib>

// Unidades: cp depois da escala/fase e regra50; a TT guarda uncorrected.
// A correcção e o limite de pesquisa não se tornam alvos estáticos um do outro.
struct EvalContext {
    int uncorrected = SCORE_NONE;
    int corrected = SCORE_NONE;
    int estimate = SCORE_NONE;
    bool valid() const {
        return uncorrected != SCORE_NONE && corrected != SCORE_NONE &&
               std::abs(uncorrected) < SCORE_TB_WIN && std::abs(corrected) < SCORE_TB_WIN;
    }
    int correction_size() const { return valid() ? std::abs(corrected - uncorrected) : 0; }
    // Mesmas unidades nas margens de nó e de lance. Não é uma probabilidade.
    int reserve(int margin) const { return std::min(correction_size(), std::max(0, margin)); }
    void refine(int score, Bound bound) {
        estimate = corrected;
        if (score != SCORE_NONE &&
            (bound == BOUND_EXACT || (bound == BOUND_LOWER && score > estimate) ||
             (bound == BOUND_UPPER && score < estimate))) estimate = score;
    }
};

struct SearchContext {
    EvalContext eval;
    bool root, pv, cutnode, in_check, excluded, improving;
    bool can_prune_node() const {
        return !pv && !in_check && !excluded && eval.corrected != SCORE_NONE;
    }
    bool can_prune_moves(int best, bool material_allowed) const {
        return !root && best > -SCORE_TB_WIN && material_allowed;
    }
};
