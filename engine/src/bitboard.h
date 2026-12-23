// BOTKILL V9 — bitboards e ataques.
// Peças deslizantes: PEXT no x86 com BMI2, «fancy magics» no resto (ARM). Os números mágicos
// procuram-se no arranque com um gerador fixo, por isso o resultado é sempre o mesmo.
#pragma once
#include "types.h"
#if defined(__BMI2__)
#include <immintrin.h>
#endif

constexpr u64 FILE_A = 0x0101010101010101ULL;
constexpr u64 FILE_H = FILE_A << 7;
constexpr u64 RANK_1 = 0xFFULL;
constexpr u64 RANK_8 = RANK_1 << 56;

inline int popcount(u64 b) { return __builtin_popcountll(b); }
inline int lsb(u64 b) { return __builtin_ctzll(b); }
inline int msb(u64 b) { return 63 - __builtin_clzll(b); }
inline int pop_lsb(u64& b) { int s = lsb(b); b &= b - 1; return s; }
constexpr u64 bb(int sq) { return 1ULL << sq; }
inline bool more_than_one(u64 b) { return b & (b - 1); }

extern u64 PAWN_ATT[2][64];
extern u64 KNIGHT_ATT[64];
extern u64 KING_ATT[64];
extern u64 BETWEEN[64][64];   // casas estritamente entre a e b (alinhadas), senão 0
extern u64 LINE[64][64];      // linha inteira que passa por a e b (alinhadas), senão 0

struct Magic {
    u64 mask;
    u64 magic;
    u64* attacks;
    int shift;
    inline unsigned index(u64 occ) const {
#if defined(__BMI2__)
        return unsigned(_pext_u64(occ, mask));
#else
        return unsigned(((occ & mask) * magic) >> shift);
#endif
    }
};
extern Magic ROOK_M[64], BISHOP_M[64];

inline u64 rook_att(int sq, u64 occ) { return ROOK_M[sq].attacks[ROOK_M[sq].index(occ)]; }
inline u64 bishop_att(int sq, u64 occ) { return BISHOP_M[sq].attacks[BISHOP_M[sq].index(occ)]; }
inline u64 queen_att(int sq, u64 occ) { return rook_att(sq, occ) | bishop_att(sq, occ); }

inline u64 attacks_of(PieceType pt, int sq, u64 occ) {
    switch (pt) {
        case KNIGHT: return KNIGHT_ATT[sq];
        case BISHOP: return bishop_att(sq, occ);
        case ROOK: return rook_att(sq, occ);
        case QUEEN: return queen_att(sq, occ);
        case KING: return KING_ATT[sq];
        default: return 0;
    }
}

template <Color C> constexpr u64 shift_up(u64 b) { return C == WHITE ? b << 8 : b >> 8; }
inline u64 pawn_attacks_bb(Color c, u64 pawns) {
    return c == WHITE ? ((pawns & ~FILE_A) << 7) | ((pawns & ~FILE_H) << 9)
                      : ((pawns & ~FILE_A) >> 9) | ((pawns & ~FILE_H) >> 7);
}

void init_bitboards();
