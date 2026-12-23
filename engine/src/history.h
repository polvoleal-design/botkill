// BOTKILL V9 — histórias. Fórmula de actualização com gravidade: h += b - h*|b|/MAX.
#pragma once
#include "position.h"
#include "params.h"
#include <cstring>

constexpr int HIST_MAX = 16384;

inline void hist_update(i16& h, int bonus) {
    bonus = bonus > HIST_MAX ? HIST_MAX : (bonus < -HIST_MAX ? -HIST_MAX : bonus);
    h += i16(bonus - int(h) * (bonus < 0 ? -bonus : bonus) / HIST_MAX);
}
inline int hist_bonus(int depth) {
    int b = P::hist_bonus_mult * depth - P::hist_bonus_off;
    return b > P::hist_bonus_max ? P::hist_bonus_max : (b < 0 ? 0 : b);
}
inline int hist_malus(int depth) {
    int b = P::hist_malus_mult * depth - P::hist_malus_off;
    return b > P::hist_malus_max ? P::hist_malus_max : (b < 0 ? 0 : b);
}

// casas atacadas pelo adversário de quem joga (para a história indexada por ameaças)
inline u64 enemy_threats(const Position& pos) {
    return pos.attacks_by(~pos.side_to_move());
}

using ContHist = i16[12][64];   // indexada pela peça e destino do lance actual

struct Histories {
    // calmos: [cor][origem atacada][destino atacado][origem*64+destino]
    i16 quiet[2][2][2][4096];
    // capturas: [peça][destino][tipo capturado]
    i16 capture[12][64][6];
    // continuação: [peça anterior][destino anterior] -> ContHist
    ContHist cont[12][64];
    // correcção da avaliação estática
    i16 corr_pawn[2][16384];
    i16 corr_previous[2][12][64]; // contexto do lance anterior, só na pesquisa principal
    i16 corr_np[2][2][16384];
    // corr_more (V13): menores (C,B,R) e maiores (T,D,R) por chave, ameaças às nossas peças, e pares de lances
    // [peça/destino de há k meios-lances][peça/destino do lance anterior], k = 2..7 (forma do Sirius).
    i16 corr_minor[2][16384], corr_major[2][16384], corr_thr[2][16384];
    i16 corr_cont[12][64][12][64];
    Move counter[12][64];
    // história por estrutura de peões: [chave dos peões & 1023][peça][destino]
    i16 pawn_hist[1024][12][64];

    void clear() { std::memset(this, 0, sizeof(*this)); }
};
