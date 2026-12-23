// BOTKILL V10 — rede (NNUE). Lê os formatos do treinador do projecto:
//   XZ02 (pura) / XZ03 (residual — não suportada) / XZ04 (baldes de saída + SCReLU) /
//   XZ06 (= XZ04 + mapa de baldes do rei e espelho horizontal declarados no próprio ficheiro).
// Entradas: 768 = peça (12, relativa à perspectiva) x casa (64), uma vez por balde do rei. Perspectiva
// preta = cores trocadas e tabuleiro virado na vertical; com espelho, o rei nas colunas e-h vira também
// o tabuleiro na horizontal. Saída: [acumulador de quem joga | do outro] -> balde por material.
// A conta é inteira e exacta (soma em 64 bits), igual à da V8, para se poder provar bit a bit.
#pragma once
#include "position.h"
#include <string>
#include <vector>
#include <iosfwd>
#include <cstdlib>
#include <new>
#if defined(__linux__)
#include <sys/mman.h>
#endif

// 09/11 (velocidade): alocador das tabelas grandes da rede (peças ~19 MB, ameaças+pares ~49 MB). Em Linux pede páginas grandes
// (2 MB, madvise MADV_HUGEPAGE): cada coluna lida cai noutra página e com páginas de 4 KB isso é uma falha de TLB por coluna.
// Noutros sistemas é um alocador alinhado normal. Não muda nenhuma conta.
template <class T> struct Grande {
    using value_type = T;
    Grande() = default;
    template <class U> Grande(const Grande<U>&) {}
    T* allocate(std::size_t n) {
        const std::size_t al = 2u << 20, bytes = ((n * sizeof(T) + al - 1) / al) * al;
        void* p = std::aligned_alloc(al, bytes);
        if (!p) std::abort();   // o motor compila sem excepções
#if defined(__linux__) && defined(MADV_HUGEPAGE)
        madvise(p, bytes, MADV_HUGEPAGE);
#endif
        return static_cast<T*>(p);
    }
    void deallocate(T* p, std::size_t) { std::free(p); }
    template <class U> bool operator==(const Grande<U>&) const { return true; }
    template <class U> bool operator!=(const Grande<U>&) const { return false; }
};

constexpr int NNUE_MAX_H = 1024;
constexpr int NNUE_THREAT_FLAGS = 5;   // peão, cavalo, bispo, torre, dama: "alguma peça própria deste tipo está atacada"
constexpr int NNUE_PAIR_INPUTS = 128 * 127 / 2;
constexpr int NNUE_MAX_PAIR_H = 64;
constexpr int NNUE_MAX_MIX_H = 64;

struct Network {
    int H = 0, buckets = 1, king_zones = 1, threat_flags = 0;   // king_zones = número de baldes do rei
    bool screlu = false;
    bool w2_small = false; // todos |W2| <= 258: x·w cabe em 16 bits e a SCReLU faz-se como x·(x·w), exacta
    bool mirror = false;   // rei nas colunas e-h (na perspectiva própria) vira o tabuleiro na horizontal
    u8 bucket_of[64] = {}; // casa do rei (perspectiva própria, já espelhada se mirror) -> balde
    double scale = 400.0;
    std::vector<i16, Grande<i16>> W;    // [768*king_zones + threat_flags][H] (transposta: a coluna de cada entrada é contígua)
    std::vector<i16> TD;   // [32][H]: soma das colunas de ameaça para cada combinação dos 5 sinais (vazia sem ameaças)
    std::vector<i16> B;    // [H]
    std::vector<i16> W2;   // [buckets][2H]
    std::vector<i32> B2;   // [buckets]
    // XZ12: base SCReLU preservada + via de pares de peões + combinação.
    int pair_h = 0, mix_h = 0;
    // XZ07 (V13): cabeça escondida somada à saída linear. L1 int8 [buckets][mlp1][mlp_stride] sobre q = floor(SCReLU/127);
    // L2/L3 em vírgula flutuante. Saída em unidades da rede (x scale), somada ao cp da cabeça linear.
    int mlp1 = 0, mlp2 = 0, mlp_stride = 0;
    std::vector<int8_t> M1;
    std::vector<int8_t> M1b;   // l1==16: [buckets][2H/4 blocos][16 neurónios][4] para a inferência esparsa
    std::vector<float> MB1, M2, MB2, M3, MB3;
    std::vector<float> M2t;    // l1=16,l2=32: L2 transposta [buckets][16][32]
    bool correction_nonzero = false;
    std::vector<i16> PW, PB; // [8128][pair_h], [pair_h]; acumulador em int32
    std::vector<i16> MW, RW; // [mix_h][2H+2pair_h], [buckets][mix_h]
    std::vector<i32> MB, RB; // vieses em unidades 127*64
    // Representação derivada exacta para DOTPROD; os pesos do ficheiro não mudam.
    int mix_stride = 0;
    std::vector<int8_t> MW8;
    std::vector<std::vector<std::pair<int, i16>>> MW_extra;
    // XZ15 (V15, 02/11/2026): rede treinada no Bullet. FT = W/B acima (i16, Q0=255, 16 baldes do rei com espelho);
    // pairwise x = clamp(a,0,255)·clamp(b,0,255) >> 9 (0..127), a = canal j, b = canal j+H/2; L1 int8 Q=64
    // [baldes][16][2H/2]; L2 [baldes][32][16] (guardada transposta [baldes][16][32]) e L3 [baldes][32] em float32,
    // multiplicação e soma separadas (sem FMA), pela ordem fixa de prova_v15.py; saída × scale (escala do alvo).
    bool v15 = false;
    // XZ16 (V16, 06/11/2026) = XZ15 + colunas de ameaças TW [59 808][H] (i16, Q0=255), somadas ao acumulador em cada avaliação.
    int threats_n = 0;
    bool threats_i16 = false;   // |viés| + 32·max|coluna PSQ| + 64·max|coluna de ameaça| <= 32767: somar em i16 é exacto
    std::vector<i16> TW;
    std::vector<int8_t, Grande<int8_t>> TW8;    // V16: cópia em 8 bits quando todos os |TW| <= 127 (soma com alargamento, metade da memória)
    std::vector<int8_t> V1W;
    int pair_rnd = 0;           // 13/11: 256 (arredonda o produto pairwise) só se o ficheiro trouxer o trailer L1K1 (rede nova); 0 = corta, como as redes antigas
    std::vector<float> V1K;     // 13/11 (Carlos): escala da L1 por neurónio [ob*l1] = 512/(65025·S_n); sem trailer = 512/(65025·64) para todos (rede antiga)
    std::vector<int8_t> V1S;    // 09/11: V1W por blocos de 4 entradas [balde][H/4][16 neurónios][4] para a L1 esparsa
    std::vector<float> V1B, V2T, V2B, V3W, V3B;
    // XZ17 (V17, 09/11/2026) = XZ16 + pares de peões (4 560 colunas a seguir às ameaças) + cabeça Stormphrax: L1 32 por balde,
    // dupla activação (CReLU ‖ SCReLU = 64) -> L2 64 -> 64 CReLU -> L3 sobre (L2 + salto da L1). Mesmos vectores V1*/V2*/V3* com L1=32.
    bool v17 = false;     // cabeça grande (L1 32, L2 64, salto)
    bool peoes = false;   // XZ17: pares de peões nas colunas de ameaças (qualquer cabeça)
    int tmax = 64;   // nº máximo de colunas de ameaça/par activas por perspectiva para a soma em i16 ser exacta (calculado ao carregar)
    bool load(const std::string& path, std::string& err);
private:
    bool read(std::istream& f, std::string& err, bool allow_v12);
};

extern Network NET;

struct alignas(64) Accumulator {
    i16 v[2][NNUE_MAX_H];
    int kz[2];   // chave do rei (balde*2 + espelho) usada para construir v[]; 0 numa rede sem baldes nem espelho
    bool ok[2];  // cada perspectiva pode conservar um antepassado válido diferente
};

// Tabela Finny (técnica do Stockfish): por perspectiva e zona do rei, o último acumulador construído
// e as peças que o formaram. Um refresh parte daqui e só soma/subtrai as peças que mudaram.
struct alignas(64) FinnyEntry {
    i16 v[NNUE_MAX_H];
    u64 bb[12];
    bool valid;
};

// V16: soma das colunas de ameaça por nível da pilha (sem a parte PSQ) e o conjunto ordenado de características que a formou,
// por perspectiva (cor absoluta). O conjunto é função só da posição, por isso pode ser comparado com o de qualquer antepassado.
struct alignas(64) ThreatAcc {
    i16 v[2][NNUE_MAX_H];
    int n[2];     // número de ameaças activas de cada perspectiva (para a prova de que i16 não transborda)
    bool ok[2];
};

struct alignas(64) PawnAccumulator {
    i32 v[2][NNUE_MAX_PAIR_H];
    u64 bb[2];
    bool valid = false;
};

class NNUE {
public:
    void reset() {
        for (auto& a : acc) a.ok[WHITE] = a.ok[BLACK] = false;
        for (auto& t : tacc) t.ok[0] = t.ok[1] = false;
        for (auto& p : finny) for (auto& e : p) e.valid = false;
        pawns.valid = false;
        for (auto& e : pawn_cache) e.valid = false;
    }
    void invalidate(int idx) { acc[idx].ok[WHITE] = acc[idx].ok[BLACK] = false; tacc[idx].ok[0] = tacc[idx].ok[1] = false; }
    int evaluate(const Position& pos);   // centipeões do ponto de vista de quem joga
    bool forcar_completo = false;        // V16: referência das provas (ameaças recalculadas do zero, soma em 32 bits)
private:
    void refresh_side(const Position& pos, int idx, Color c);
    void apply_side(const DirtyPiece& d, const Accumulator& from, Accumulator& to, Color c);
    void update_pawns(const Position& pos);
    double correction(const Position& pos, const Accumulator& a, int bucket);
    double mlp_head(const Accumulator& a, Color us, int bucket);
    double v15_head(const Accumulator& a, Color us, int bucket, const ThreatAcc* T = nullptr);
    double v17_head(const Accumulator& a, Color us, int bucket, const ThreatAcc* T = nullptr);
    Accumulator acc[1024];
    ThreatAcc tacc[1024];
    const i16* threat_sum(const Position& pos, int idx, Color c);
    FinnyEntry finny[2][128];   // indexada pela chave do rei (até 64 baldes x 2 espelhos)
    PawnAccumulator pawns;
    PawnAccumulator pawn_cache[32];
};

// Peões: token = cor relativa*64 + casa relativa. Sem balde/espelho do rei.
inline int pawn_token(Color perspective, Color color, int sq) {
    return int(color != perspective) * 64 + (sq ^ (perspective == BLACK ? 56 : 0));
}
inline int pawn_pair_index(int a, int b) {
    if (a > b) { const int t = a; a = b; b = t; }
    return b * (b - 1) / 2 + a; // a < b; pares sem ordem, sem auto-pares
}

// key = chave do rei da perspectiva (balde*2 + espelho). Com key sempre 0 (rede sem baldes nem
// espelho) isto reduz-se exactamente à conta antiga; com 64 baldes sem espelho, balde = casa do rei.
inline int feature(Color persp, Piece p, int sq, int key) {
    sq ^= (key & 1) * 7;   // espelho horizontal
    int base = persp == WHITE ? p * 64 + sq : ((p + 6) % 12) * 64 + (sq ^ 56);
    return (key >> 1) * 768 + base;
}
// chave do rei da perspectiva persp, dada a casa do rei dessa cor
inline int king_key(Color persp, int king_sq) {
    const int s = persp == WHITE ? king_sq : (king_sq ^ 56);
    const int m = NET.mirror && (s & 7) >= 4;
    return NET.bucket_of[m ? (s ^ 7) : s] * 2 + m;
}

// bits 0-4: peças brancas (P,N,B,R,Q) atacadas pelas pretas; bits 5-9: peças pretas atacadas pelas brancas.
// Uma só função para a avaliação e para o pré-cálculo dos dados de treino.
int threat_flag_bits(const Position& pos);
