// BOTKILL V9 — tabela de transposição: clusters de 3 entradas (32 bytes), idade de 5 bits,
// substituição por profundidade − 8·idade. Partilhada entre fios (escritas sem tranca, como é costume).
#pragma once
#include "types.h"
#include <cstring>
#include <cstdlib>

enum Bound : u8 { BOUND_NONE = 0, BOUND_UPPER = 1, BOUND_LOWER = 2, BOUND_EXACT = 3 };
constexpr int SCORE_NONE = 32001;
constexpr int SCORE_INF = 32000;
constexpr int SCORE_MATE = 31000;
constexpr int SCORE_MATE_IN_MAX = SCORE_MATE - MAX_PLY;
// faixa das tabelas: SCORE_TB_WIN < v < SCORE_MATE_IN_MAX (ganho pela tabela a ply p = SCORE_MATE_IN_MAX - 1 - p)
constexpr int SCORE_TB_WIN = SCORE_MATE_IN_MAX - MAX_PLY - 1;

struct TTEntry {
    u16 key16;
    u16 move;
    i16 score;
    i16 eval;
    u8 depth8;       // profundidade + 4 (0 = vazia)
    u8 genbound;     // idade (5 bits) | pv (1) | bound (2)
    int depth() const { return int(depth8) - 4; }
    Bound bound() const { return Bound(genbound & 3); }
    bool pv() const { return genbound & 4; }
};
struct alignas(32) TTCluster { TTEntry e[3]; char pad[2]; };
static_assert(sizeof(TTCluster) == 32, "cluster de 32 bytes");

inline int score_to_tt(int s, int ply) {
    if (s >= SCORE_TB_WIN) return s + ply;
    if (s <= -SCORE_TB_WIN) return s - ply;
    return s;
}
inline int score_from_tt(int s, int ply) {
    if (s == SCORE_NONE) return s;
    if (s >= SCORE_TB_WIN) return s - ply;
    if (s <= -SCORE_TB_WIN) return s + ply;
    return s;
}

class TT {
public:
    ~TT() { std::free(table); }
    void resize(size_t mb) {
        std::free(table);
        n = (mb * 1024 * 1024) / sizeof(TTCluster);
        table = static_cast<TTCluster*>(std::aligned_alloc(64, ((n * sizeof(TTCluster) + 63) / 64) * 64));
        clear();
    }
    void clear() { std::memset(table, 0, n * sizeof(TTCluster)); gen = 0; }
    void new_search() { gen = u8((gen + 8) & 0xF8); }
    TTCluster* cluster(u64 key) const { return &table[(unsigned __int128)key * n >> 64]; }
    void prefetch(u64 key) const { __builtin_prefetch(cluster(key)); }

    bool probe(u64 key, TTEntry*& out) const {
        TTCluster* c = cluster(key);
        u16 k = u16(key);
        for (auto& e : c->e)
            if (e.key16 == k && e.depth8) { out = &e; return true; }
        // escolhe a entrada a substituir: menor profundidade − 8·idade
        TTEntry* r = &c->e[0];
        for (int i = 1; i < 3; i++)
            if (c->e[i].depth8 - 8 * age(c->e[i]) < r->depth8 - 8 * age(*r)) r = &c->e[i];
        out = r;
        return false;
    }
    void store(TTEntry* e, u64 key, int score, int eval, Move m, int depth, Bound b, bool pv, int ply) {
        u16 k = u16(key);
        if (!m.is_null() || e->key16 != k) e->move = m.v;
        if (b == BOUND_EXACT || e->key16 != k || depth + 4 + 2 * pv > e->depth8 - 4 + 4 || age(*e)) {
            e->key16 = k;
            e->score = i16(score_to_tt(score, ply));
            e->eval = i16(eval);
            e->depth8 = u8(depth + 4);
            e->genbound = u8(gen | (pv ? 4 : 0) | b);
        }
    }
    int hashfull() const {
        int c = 0;
        for (size_t i = 0; i < 1000 && i < n; i++)
            for (auto& e : table[i].e) c += e.depth8 && (e.genbound & 0xF8) == gen;
        return c / 3;
    }
private:
    int age(const TTEntry& e) const { return ((gen - (e.genbound & 0xF8)) & 0xF8) >> 3; }
    TTCluster* table = nullptr;
    size_t n = 0;
    u8 gen = 0;
};

extern TT TTABLE;
