#pragma once
#include "movepick.h"
#include "nnue.h"
#include "tt.h"
#include "root_budget.h"
#include "move_plan.h"
#include <atomic>
#include <chrono>
#include <vector>

struct SearchStack {
    int ply = 0;
    Move move, excluded, killer;
    Piece moved = NO_PIECE;
    int static_eval = SCORE_NONE;
    ContHist* cont = nullptr;
    bool in_check = false, tt_pv = false;
    int cutoffs = 0;
    i16* qh = nullptr;   // entrada da história de calmos do lance jogado neste nível (nulo se não for calmo)
    int played = 0;      // nº de lances já jogados neste nó quando se pesquisa o filho
    int reduction = 0;   // redução (nível) aplicada ao lance que se pesquisa a partir deste nível (hindsight)
    Move pv[MAX_PLY + 1];
    int pv_len = 0;
};

struct SearchResult { Move best; int score; int depth; u64 nodes; };

class Worker {
public:
    Worker();
    ~Worker();
    SearchResult go(Position& root, const Limits& lim, bool report);
    void clear() { hist->clear(); nn.reset(); }
    u64 nodes = 0;
    bool silent = false;

private:
    int search(int alpha, int beta, int depth, bool cutnode, SearchStack* ss, bool pv);
    int qsearch(int alpha, int beta, SearchStack* ss, bool pv);
    int corrected(int raw, const SearchStack* ss = nullptr) const;
    void update_corr(int diff, int depth, const SearchStack* ss);
    void update_quiets(SearchStack* ss, Move best, const Move* quiets, int nq, int depth, u64 threats);
    void update_cont(SearchStack* ss, Piece pc, int to, int bonus);
    bool time_up();
    int eval_now();
    int eval_base();          // nota da rede com eval_mult e escala por fase, sem a regra dos 50 lances
    int damp50(int v) const;  // aplica o amortecimento pela regra dos 50 lances da posição actual

    Position pos;
    NNUE nn;
    Histories* hist;
    SearchStack stack_storage[MAX_PLY + 16];
    int seldepth = 0;
    Limits lim;
    std::chrono::steady_clock::time_point start;
    i64 soft_ms = 0, hard_ms = 0;
    u64 root_move_nodes[4096];
    RootBudget root_budget;
    MovePlanCounters plan_counters;
    int nmp_min_ply = 0;
};

extern std::atomic<bool> STOP;
extern int MOVE_OVERHEAD;   // ms descontados ao relógio (opção UCI "Move Overhead"; depende da máquina, não se afina)
void init_search();
i64 elapsed_ms(std::chrono::steady_clock::time_point t0);
