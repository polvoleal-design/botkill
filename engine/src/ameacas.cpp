// V16: ameaças da rede (ver ameacas.h). Cada passo segue o Rust linha a linha; a paridade dos índices é provada
// contra o próprio treinador (V16_INDICES) antes de qualquer jogo.
#include "ameacas.h"
#include <cassert>
#include <cstdlib>
#include <algorithm>
#include <cstring>

namespace {

// Tabelas por tipo atacante não-peão: 0 = cavalo, 1 = bispo, 2 = torre, 3 = dama (PieceType − 1).
u64 EMPTY_ATT[4][64];
int IDX[4][64];
unsigned char RANK[4][64][64];   // 08/11 (Álvaro): popcount(EMPTY_ATT[k][src] & ((1<<dest)-1)) pré-calculado
int COUNT[4];
int TARGETS[4][12];
int PAWN_MAP[12];
int OFFSETS[5];
bool PRONTO = false;

// make_targets: tipo válido v (0..5, peça de quem joga) -> i; o mesmo tipo do outro lado (v+6) -> i+N; resto -1.
void make_targets(int* t, std::initializer_list<int> valid) {
    for (int i = 0; i < 12; i++) t[i] = -1;
    const int n = int(valid.size());
    int i = 0;
    for (int v : valid) { t[v] = i; t[v + 6] = i + n; i++; }
}

inline int map_single(int pt, int src, int dest, int target) {
    if (pt == PAWN) {
        if (PAWN_MAP[target] < 0) return -1;
        const int diff = std::abs(dest - src);
        const int id = diff == (dest > src ? 7 : 9) ? 0 : 1;
        const int attack = 2 * (src % 8) + id - 1;
        return PAWN_MAP[target] * 84 + (src / 8 - 1) * 14 + attack;
    }
    const int k = pt - 1;
    if (TARGETS[k][target] < 0 || (dest > src && target % 6 == pt)) return -1;
    const int idx = IDX[k][src] + RANK[k][src][dest];
    return OFFSETS[k] + TARGETS[k][target] * COUNT[k] + idx;
}

}  // namespace

void ameacas_init() {
    if (PRONTO) return;
    for (int sq = 0; sq < 64; sq++) {
        EMPTY_ATT[0][sq] = KNIGHT_ATT[sq];
        EMPTY_ATT[1][sq] = bishop_att(sq, 0);
        EMPTY_ATT[2][sq] = rook_att(sq, 0);
        EMPTY_ATT[3][sq] = bishop_att(sq, 0) | rook_att(sq, 0);
    }
    for (int k = 0; k < 4; k++) {
        int c = 0;
        for (int sq = 0; sq < 64; sq++) { IDX[k][sq] = c; c += popcount(EMPTY_ATT[k][sq]); }
        COUNT[k] = c;
    }
    for (int k = 0; k < 4; k++)
        for (int src = 0; src < 64; src++)
            for (int dest = 0; dest < 64; dest++)
                RANK[k][src][dest] = (unsigned char)popcount(EMPTY_ATT[k][src] & ((1ULL << dest) - 1));
    // contagens do Rust: cavalo 336, bispo 560, torre 896, dama 1456
    if (COUNT[0] != 336 || COUNT[1] != 560 || COUNT[2] != 896 || COUNT[3] != 1456) std::abort();
    make_targets(PAWN_MAP, {KNIGHT, ROOK});
    make_targets(TARGETS[0], {PAWN, KNIGHT, BISHOP, ROOK, QUEEN});
    make_targets(TARGETS[1], {PAWN, KNIGHT, BISHOP, ROOK});
    make_targets(TARGETS[2], {PAWN, KNIGHT, BISHOP, ROOK});
    make_targets(TARGETS[3], {PAWN, KNIGHT, BISHOP, ROOK, QUEEN});
    const int mult[4] = {10, 8, 8, 10};
    OFFSETS[0] = 4 * 84;
    for (int k = 0; k < 4; k++) OFFSETS[k + 1] = OFFSETS[k] + mult[k] * COUNT[k];
    if (2 * OFFSETS[4] != AMEACAS_N) std::abort();
    PRONTO = true;
}

bool PEOES_ON = false;

int peoes_lista(u64 brancos, u64 pretos, int mask, int c, u16* out) {
    // id = (cor ≠ c)·48 + (casa ^ mask) − 8; índice = hi(hi−1)/2 + lo. Pares por casa absoluta (a adjacência de colunas não
    // muda com as viragens), por isso a lista é a do treinador como conjunto.
    constexpr u64 FA = 0x0101010101010101ULL;
    int sq[16], id[16], n = 0;
    const u64 meio = 0x00FFFFFFFFFFFF00ULL;
    for (int col = 0; col < 2; col++) {
        u64 bb = (col == WHITE ? brancos : pretos) & meio;
        while (bb && n < 16) { const int s = pop_lsb(bb); sq[n] = s; id[n] = (col != c ? 48 : 0) + (s ^ mask) - 8; n++; }
    }
    int k = 0;
    for (int i = 0; i < n; i++) {
        const int f = sq[i] & 7;
        const u64 viz = (FA << f) | (f > 0 ? FA << (f - 1) : 0) | (f < 7 ? FA << (f + 1) : 0);
        for (int j = i + 1; j < n; j++) {
            if (!(viz >> sq[j] & 1)) continue;
            const int hi = std::max(id[i], id[j]), lo = std::min(id[i], id[j]);
            out[k++] = u16(AMEACAS_N + hi * (hi - 1) / 2 + lo);
        }
    }
    return k;
}

// Variação dos pares entre dois conjuntos de peões (pai -> filho) sem listas completas: um par entre dois peões que não
// mudaram é igual nos dois lados; os que saem têm um peão que saiu (só no pai), os que entram um peão que entrou (só no
// filho). Um par com os dois peões a sair (ou a entrar) conta uma vez (chave cor·64 + casa crescente).
static int peoes_pares_de(const u64 todos[2], const u64 mud[2], int mask, int c, u16* out) {
    constexpr u64 FA = 0x0101010101010101ULL, MEIO = 0x00FFFFFFFFFFFF00ULL;
    int k = 0;
    for (int ca = 0; ca < 2; ca++) {
        u64 m = mud[ca] & MEIO;
        while (m) {
            const int a = pop_lsb(m);
            const int f = a & 7;
            const u64 viz = (FA << f) | (f > 0 ? FA << (f - 1) : 0) | (f < 7 ? FA << (f + 1) : 0);
            const int ia = (ca != c ? 48 : 0) + (a ^ mask) - 8;
            for (int cb = 0; cb < 2; cb++) {
                u64 q = todos[cb] & MEIO & viz;
                while (q) {
                    const int b = pop_lsb(q);
                    if (cb == ca && b == a) continue;
                    if ((mud[cb] >> b & 1) && cb * 64 + b < ca * 64 + a) continue;   // já contado a partir de b
                    const int ib = (cb != c ? 48 : 0) + (b ^ mask) - 8;
                    const int hi = std::max(ia, ib), lo = std::min(ia, ib);
                    out[k++] = u16(AMEACAS_N + hi * (hi - 1) / 2 + lo);
                }
            }
        }
    }
    return k;
}

static inline int peoes_mask(const Position& pos, int c) {
    return (c == BLACK ? 56 : 0) ^ ((pos.king_sq(Color(c)) & 7) > 3 ? 7 : 0);
}

void peoes_indices(const Position& pos, std::vector<int>& stm, std::vector<int>& ntm) {
    stm.clear(); ntm.clear();
    u16 b[128];
    const Color us = pos.side_to_move();
    for (int k = 0; k < 2; k++) {
        const int c = k == 0 ? int(us) : int(~us);
        const int n = peoes_lista(pos.pieces(WHITE, PAWN), pos.pieces(BLACK, PAWN), peoes_mask(pos, c), c, b);
        for (int i = 0; i < n; i++) (k == 0 ? stm : ntm).push_back(int(b[i]) - AMEACAS_N);
    }
}

void ameacas_indices(const Position& pos, std::vector<int>& stm, std::vector<int>& ntm) {
    stm.clear(); ntm.clear();
    if (PEOES_ON) {
        peoes_indices(pos, stm, ntm);
        for (int& x : stm) x += AMEACAS_N;
        for (int& x : ntm) x += AMEACAS_N;
    }
    const Color us = pos.side_to_move();
    // tabuleiro relativo a quem joga (como o bulletformat): virar na vertical e trocar cores quando jogam as pretas
    u64 side[2] = {0, 0}, type[6] = {0, 0, 0, 0, 0, 0};
    int pieces[64];
    for (int s = 0; s < 64; s++) pieces[s] = 13;
    for (int sq = 0; sq < 64; sq++) {
        const Piece p = pos.piece_on(sq);
        if (p == NO_PIECE) continue;
        const int pt = int(p) % 6, col = int(p) / 6;
        const int rs = us == WHITE ? sq : (sq ^ 56);
        const int rside = col == int(us) ? 0 : 1;
        side[rside] |= 1ULL << rs;
        type[pt] |= 1ULL << rs;
        pieces[rs] = 6 * rside + pt;
    }
    const u64 occ = side[0] | side[1];
    const int stm_king = lsb(side[0] & type[KING]);
    const int ntm_king = lsb(side[1] & type[KING]);
    const int stm_mask = stm_king % 8 > 3 ? 7 : 0;
    const int ntm_mask = 56 ^ (ntm_king % 8 > 3 ? 7 : 0);
    const int half = AMEACAS_N / 2;
    for (int s = 0; s < 2; s++) {
        const int stm_off = half * s, ntm_off = half * (s ^ 1);
        for (int pt = PAWN; pt < KING; pt++) {
            u64 bb = side[s] & type[pt];
            while (bb) {
                const int sq = pop_lsb(bb);
                u64 att;
                switch (pt) {
                    case PAWN: att = PAWN_ATT[s == 0 ? WHITE : BLACK][sq]; break;
                    case KNIGHT: att = KNIGHT_ATT[sq]; break;
                    case BISHOP: att = bishop_att(sq, occ); break;
                    case ROOK: att = rook_att(sq, occ); break;
                    default: att = queen_att(sq, occ); break;
                }
                att &= occ;
                while (att) {
                    const int dest = pop_lsb(att);
                    const int target = pieces[dest];
                    const int i = map_single(pt, sq ^ stm_mask, dest ^ stm_mask, target);
                    if (i >= 0) stm.push_back(stm_off + i);
                    const int j = map_single(pt, sq ^ ntm_mask, dest ^ ntm_mask, (target + 6) % 12);
                    if (j >= 0) ntm.push_back(ntm_off + j);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// V16 incremental (07/11/2026). Mesmo índice que ameacas_indices, mas calculado por perspectiva em casas absolutas:
// para a perspectiva c, casa relativa = casa ^ (c preta ? 56 : 0) ^ (rei de c nas colunas e-h ? 7 : 0); lado do
// atacante relativo = 0 se for de c; vítima relativa = 6·(vítima não é de c) + tipo. (Demonstração: a lista "stm" de
// ameacas_indices é exactamente isto com c = quem joga, e a "ntm" é isto com c = o outro.)
bool AMEACAS_ON = false;
const i16* AMEACAS_TW = nullptr;
int AMEACAS_H = 0;

namespace {

inline u64 ataques(PieceType pt, Color col, int sq, u64 occ) {
    switch (pt) {
        case PAWN: return PAWN_ATT[col][sq];
        case KNIGHT: return KNIGHT_ATT[sq];
        case BISHOP: return bishop_att(sq, occ);
        case ROOK: return rook_att(sq, occ);
        default: return queen_att(sq, occ);
    }
}

// Os tipos excluídos por map_single são os mesmos nas duas perspectivas.
// Filtrá-los antes de enumerar casas evita construir dois índices que seriam -1.
template <class B> static inline u64 alvos_validos(const B& pos, PieceType pt) {
    if (pt == PAWN) return pos.pieces(KNIGHT, ROOK);
    u64 targets = pos.pieces() & ~pos.pieces(KING);
    if (pt == BISHOP || pt == ROOK) targets &= ~pos.pieces(QUEEN);
    return targets;
}

struct Persp {
    int mask[2];
    template <class B> explicit Persp(const B& pos) {
        for (int c = 0; c < 2; c++)
            mask[c] = (c == BLACK ? 56 : 0) ^ ((pos.king_sq(Color(c)) & 7) > 3 ? 7 : 0);
    }
    // índice na perspectiva c do par (atacante ap em a, vítima vp em v), ou −1
    inline int idx(int c, Piece ap, int a, Piece vp, int v) const {
        const int pt = int(type_of(ap));
        const int s = int(color_of(ap)) == c ? 0 : 1;
        const int target = 6 * (int(color_of(vp)) == c ? 0 : 1) + int(type_of(vp));
        const int i = map_single(pt, a ^ mask[c], v ^ mask[c], target);
        return i < 0 ? -1 : (AMEACAS_N / 2) * s + i;
    }
};

}  // namespace

void ameacas_persp(const Position& pos, Color c, std::vector<int>& out) {
    out.clear();
    const Persp P(pos);
    const u64 occ = pos.pieces();
    u64 at = occ & ~pos.pieces(KING);
    while (at) {
        const int a = pop_lsb(at);
        const Piece ap = pos.piece_on(a);
        u64 att = ataques(type_of(ap), color_of(ap), a, occ) & alvos_validos(pos, type_of(ap));
        while (att) {
            const int v = pop_lsb(att);
            const int i = P.idx(c, ap, a, pos.piece_on(v), v);
            if (i >= 0) out.push_back(i);
        }
    }
    if (PEOES_ON) {
        u16 b[128];
        const int n = peoes_lista(pos.pieces(WHITE, PAWN), pos.pieces(BLACK, PAWN), P.mask[c], int(c), b);
        for (int i = 0; i < n; i++) out.push_back(b[i]);
    }
}

template <class B> static u64 ameacas_alcance(const B& pos, u64 S, u64 occ_novo) {
    // S mais os deslizantes (fora de S, os mesmos antes e depois) que vêem alguma casa de S antes ou depois do lance
    const u64 occ = pos.pieces();
    const u64 BQ = pos.pieces(BISHOP, QUEEN) & ~S, RQ = pos.pieces(ROOK, QUEEN) & ~S;
    u64 A = S, s = S;
    while (s) {
        const int q = pop_lsb(s);
        A |= (bishop_att(q, occ) | bishop_att(q, occ_novo)) & BQ;
        A |= (rook_att(q, occ) | rook_att(q, occ_novo)) & RQ;
    }
    return A;
}

template <class B> static void ameacas_locais(const B& pos, u64 A, u64 S, u64 occ_outro, AmeacaLocal& out) {
    out.n[0] = out.n[1] = 0; out.over[0] = out.over[1] = false;
    const Persp P(pos);
    const u64 occ = pos.pieces();
    auto emite = [&](Piece ap, int a, int v) {
        const Piece vp = pos.piece_on(v);
        for (int c = 0; c < 2; c++) {
            const int i = P.idx(c, ap, a, vp, v);
            if (i < 0) continue;
            if (out.n[c] == AmeacaLocal::MAX) { out.over[c] = true; continue; }
            out.f[c][out.n[c]++] = u16(i);
        }
    };
    // (i) peças nas casas mexidas: todos os seus pares
    u64 at = A & S & occ & ~pos.pieces(KING);
    while (at) {
        const int a = pop_lsb(at);
        const Piece ap = pos.piece_on(a);
        u64 att = ataques(type_of(ap), color_of(ap), a, occ) & alvos_validos(pos, type_of(ap));
        while (att) emite(ap, a, pop_lsb(att));
    }
    // (i') deslizantes fora de S (os mesmos nos dois tabuleiros): só os alvos em S ou cuja visibilidade mudou com o lance;
    // um par com vítima fora de S e visível nos dois tabuleiros não muda e fica fora das duas listas
    u64 xs = A & ~S & occ;
    while (xs) {
        const int a = pop_lsb(xs);
        const Piece ap = pos.piece_on(a);
        const u64 aq = ataques(type_of(ap), color_of(ap), a, occ), ao = ataques(type_of(ap), color_of(ap), a, occ_outro);
        u64 att = aq & alvos_validos(pos, type_of(ap)) & ((aq ^ ao) | S);
        while (att) emite(ap, a, pop_lsb(att));
    }
    // (ii) vítimas em S atacadas de fora de A: só peões e cavalos (todo o deslizante que vê S está em A)
    u64 vs = S & occ & ~pos.pieces(KING);
    while (vs) {
        const int v = pop_lsb(vs);
        u64 from = ((PAWN_ATT[BLACK][v] & pos.pieces(WHITE, PAWN)) | (PAWN_ATT[WHITE][v] & pos.pieces(BLACK, PAWN))
                    | (KNIGHT_ATT[v] & pos.pieces(KNIGHT))) & ~A;
        while (from) { const int a = pop_lsb(from); emite(pos.piece_on(a), a, v); }
    }
}

void ameacas_delta(AmeacaLocal& velho, AmeacaLocal& novo, AmeacaDelta& d) {
    // diferença de conjuntos por marcas (sem ordenar): marca[f] = 2g se f está no velho, 2g+1 se também no novo
    static thread_local u32 marca[AMEACAS_TOTAL];
    static thread_local u32 geracao = 0;
    int pos_f = 0;
    for (int c = 0; c < 2; c++) {
        d.na[c] = d.ns[c] = 0;
        if (d.full[c]) continue;
        if (velho.over[c] || novo.over[c]) { d.full[c] = true; continue; }
        if (++geracao >= 0x7fffffffu) { for (auto& m : marca) m = 0; geracao = 1; }
        const u32 g = 2 * geracao;
        const u16* x = velho.f[c]; const int nx = velho.n[c];
        const u16* y = novo.f[c]; const int ny = novo.n[c];
        for (int i = 0; i < nx; i++) marca[x[i]] = g;
        u16 add[AmeacaLocal::MAX], sub[AmeacaLocal::MAX];
        int na = 0, ns = 0;
        for (int i = 0; i < ny; i++) { if (marca[y[i]] == g) marca[y[i]] = g + 1; else add[na++] = y[i]; }
        for (int i = 0; i < nx; i++) if (marca[x[i]] == g) sub[ns++] = x[i];
        if (pos_f + na + ns > AmeacaDelta::MAX) { d.full[c] = true; continue; }
        for (int k = 0; k < na; k++) d.f[pos_f++] = add[k];
        for (int k = 0; k < ns; k++) d.f[pos_f++] = sub[k];
        d.na[c] = u8(na); d.ns[c] = u8(ns);
    }
}

void tab_de(const Position& pos, Tab& t) {
    for (int p = 0; p < 6; p++) t.bt[p] = pos.pieces(PieceType(p));
    t.bc[0] = pos.pieces(WHITE); t.bc[1] = pos.pieces(BLACK);
    std::memcpy(t.m, pos.mailbox(), sizeof(t.m));
}

void tab_desfaz(Tab& t, const DirtyPiece& d) {
    // primeiro tirar tudo o que entrou (to < 64), depois repor tudo o que saiu (from < 64): serve para captura,
    // en passant, roque e promoção (com ou sem captura) sem depender da ordem das entradas
    for (int i = 0; i < d.n; i++) if (d.to[i] < 64) {
        const u64 b = 1ULL << d.to[i];
        t.bt[type_of(d.pc[i])] &= ~b; t.bc[color_of(d.pc[i])] &= ~b; t.m[d.to[i]] = NO_PIECE;
    }
    for (int i = 0; i < d.n; i++) if (d.from[i] < 64) {
        const u64 b = 1ULL << d.from[i];
        t.bt[type_of(d.pc[i])] |= b; t.bc[color_of(d.pc[i])] |= b; t.m[d.from[i]] = d.pc[i];
    }
}

bool ameacas_rei_muda(const DirtyPiece& d, int c) {
    for (int i = 0; i < d.n; i++)
        if (type_of(d.pc[i]) == KING && int(color_of(d.pc[i])) == c && d.from[i] < 64 && d.to[i] < 64 &&
            ((d.from[i] & 7) > 3) != ((d.to[i] & 7) > 3)) return true;
    return false;
}

void ameacas_delta_tab(const Tab& pai, const Tab& filho, const DirtyPiece& dp, AmeacaDelta& d) {
    u64 S = 0;
    for (int i = 0; i < dp.n; i++) {
        if (dp.from[i] < 64) S |= 1ULL << dp.from[i];
        if (dp.to[i] < 64) S |= 1ULL << dp.to[i];
    }
    d.full[0] = ameacas_rei_muda(dp, 0); d.full[1] = ameacas_rei_muda(dp, 1);
    AmeacaLocal velho, novo;
    const u64 A = ameacas_alcance(pai, S, filho.pieces());
    ameacas_locais(pai, A, S, filho.pieces(), velho);
    ameacas_locais(filho, A, S, pai.pieces(), novo);
    // As duas listas são disjuntas: cada par listado tem atacante ou vítima numa casa mexida (com peça diferente antes e
    // depois), ou é um deslizante fora de S cujo alvo só é visível num dos tabuleiros. Logo: somar = novo, subtrair = velho.
    // V17: pares de peões — só mudam se os peões mudaram; diferença de conjuntos entre a lista do pai e a do filho
    // (a máscara de casas é a mesma nos dois: rei a mudar de metade já marcou d.full).
    const bool peoes = PEOES_ON && (pai.pieces(WHITE, PAWN) != filho.pieces(WHITE, PAWN) || pai.pieces(BLACK, PAWN) != filho.pieces(BLACK, PAWN));
    int pos_f = 0;
    for (int c = 0; c < 2; c++) {
        d.na[c] = d.ns[c] = 0;
        if (d.full[c]) continue;
        u16 pa[128], ps[128];
        int npa = 0, nps = 0;
        if (peoes) {
            // 09/11 13:30: só os pares de peões que mudaram (antes: as duas listas inteiras + ordenar = 10 % do tempo)
            const int mask = (c == BLACK ? 56 : 0) ^ ((filho.king_sq(Color(c)) & 7) > 3 ? 7 : 0);
            const u64 tp[2] = {pai.pieces(WHITE, PAWN), pai.pieces(BLACK, PAWN)};
            const u64 tf[2] = {filho.pieces(WHITE, PAWN), filho.pieces(BLACK, PAWN)};
            const u64 sai[2] = {tp[0] & ~tf[0], tp[1] & ~tf[1]}, entra[2] = {tf[0] & ~tp[0], tf[1] & ~tp[1]};
            nps = peoes_pares_de(tp, sai, mask, c, ps);
            npa = peoes_pares_de(tf, entra, mask, c, pa);
        }
        if (velho.over[c] || novo.over[c] || pos_f + novo.n[c] + velho.n[c] + npa + nps > AmeacaDelta::MAX ||
            novo.n[c] + npa > 255 || velho.n[c] + nps > 255) { d.full[c] = true; continue; }
        for (int k = 0; k < novo.n[c]; k++) d.f[pos_f++] = novo.f[c][k];
        for (int k = 0; k < npa; k++) d.f[pos_f++] = pa[k];
        for (int k = 0; k < velho.n[c]; k++) d.f[pos_f++] = velho.f[c][k];
        for (int k = 0; k < nps; k++) d.f[pos_f++] = ps[k];
        d.na[c] = u8(novo.n[c] + npa); d.ns[c] = u8(velho.n[c] + nps);
    }
    d.pronto = true;
}
