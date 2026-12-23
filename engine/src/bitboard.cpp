#include "bitboard.h"
#include <cstring>

u64 PAWN_ATT[2][64];
u64 KNIGHT_ATT[64];
u64 KING_ATT[64];
u64 BETWEEN[64][64];
u64 LINE[64][64];
Magic ROOK_M[64], BISHOP_M[64];

static u64 ROOK_TABLE[102400];
static u64 BISHOP_TABLE[5248];

static u64 slide(int sq, u64 occ, const int dirs[4][2]) {
    u64 r = 0;
    for (int d = 0; d < 4; d++) {
        int f = file_of(sq), k = rank_of(sq);
        for (;;) {
            f += dirs[d][0]; k += dirs[d][1];
            if (f < 0 || f > 7 || k < 0 || k > 7) break;
            int s = make_sq(f, k);
            r |= bb(s);
            if (occ & bb(s)) break;
        }
    }
    return r;
}
static const int RDIR[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
static const int BDIR[4][2] = {{1, 1}, {1, -1}, {-1, 1}, {-1, -1}};

// Gerador xorshift fixo: os números mágicos saem sempre iguais.
static u64 rng_state = 0x9E3779B97F4A7C15ULL;
static u64 rng() { rng_state ^= rng_state >> 12; rng_state ^= rng_state << 25; rng_state ^= rng_state >> 27; return rng_state * 2685821657736338717ULL; }
static u64 sparse() { return rng() & rng() & rng(); }

static void init_magics(Magic* M, u64* table, const int dirs[4][2]) {
    u64 occs[4096], refs[4096];
    int epoch[4096] = {0}, cur = 0;
    u64* next = table;
    for (int sq = 0; sq < 64; sq++) {
        u64 edges = ((RANK_1 | RANK_8) & ~(RANK_1 << (8 * rank_of(sq)))) |
                    ((FILE_A | FILE_H) & ~(FILE_A << file_of(sq)));
        Magic& m = M[sq];
        m.mask = slide(sq, 0, dirs) & ~edges;
        int bits = popcount(m.mask);
        m.shift = 64 - bits;
        m.attacks = next;
        int size = 0;
        u64 b = 0;
        do { occs[size] = b; refs[size] = slide(sq, b, dirs); size++; b = (b - m.mask) & m.mask; } while (b);
        next += size;
#if defined(__BMI2__)
        m.magic = 0;
        for (int i = 0; i < size; i++) m.attacks[_pext_u64(occs[i], m.mask)] = refs[i];
#else
        for (;;) {
            m.magic = sparse();
            if (popcount((m.mask * m.magic) >> 56) < 6) continue;
            cur++;
            bool ok = true;
            for (int i = 0; i < size && ok; i++) {
                unsigned idx = m.index(occs[i]);
                if (epoch[idx] < cur) { epoch[idx] = cur; m.attacks[idx] = refs[i]; }
                else if (m.attacks[idx] != refs[i]) ok = false;
            }
            if (ok) break;
        }
#endif
    }
}

void init_bitboards() {
    for (int sq = 0; sq < 64; sq++) {
        int f = file_of(sq), r = rank_of(sq);
        auto add = [&](u64& t, int df, int dr) {
            int nf = f + df, nr = r + dr;
            if (nf >= 0 && nf < 8 && nr >= 0 && nr < 8) t |= bb(make_sq(nf, nr));
        };
        PAWN_ATT[WHITE][sq] = PAWN_ATT[BLACK][sq] = KNIGHT_ATT[sq] = KING_ATT[sq] = 0;
        add(PAWN_ATT[WHITE][sq], -1, 1); add(PAWN_ATT[WHITE][sq], 1, 1);
        add(PAWN_ATT[BLACK][sq], -1, -1); add(PAWN_ATT[BLACK][sq], 1, -1);
        const int KN[8][2] = {{1, 2}, {2, 1}, {2, -1}, {1, -2}, {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2}};
        for (auto& d : KN) add(KNIGHT_ATT[sq], d[0], d[1]);
        for (int df = -1; df <= 1; df++)
            for (int dr = -1; dr <= 1; dr++)
                if (df || dr) add(KING_ATT[sq], df, dr);
    }
    init_magics(ROOK_M, ROOK_TABLE, RDIR);
    init_magics(BISHOP_M, BISHOP_TABLE, BDIR);
    for (int a = 0; a < 64; a++)
        for (int b = 0; b < 64; b++) {
            BETWEEN[a][b] = LINE[a][b] = 0;
            if (a == b) continue;
            if (bishop_att(a, 0) & bb(b)) {
                BETWEEN[a][b] = bishop_att(a, bb(b)) & bishop_att(b, bb(a));
                LINE[a][b] = (bishop_att(a, 0) & bishop_att(b, 0)) | bb(a) | bb(b);
            } else if (rook_att(a, 0) & bb(b)) {
                BETWEEN[a][b] = rook_att(a, bb(b)) & rook_att(b, bb(a));
                LINE[a][b] = (rook_att(a, 0) & rook_att(b, 0)) | bb(a) | bb(b);
            }
        }
}
