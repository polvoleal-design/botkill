#include "ameacas.h"
#include "nnue.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>
#include <cmath>
#include <utility>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__AVX2__)
#include <immintrin.h>
#endif

Network NET;

bool Network::load(const std::string& path, std::string& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = "não abre " + path; return false; }
    Network candidate;
    if (!candidate.read(f, err, true)) return false;
    *this = std::move(candidate); // um ficheiro recusado não destrói a rede carregada
    if (this == &NET) { AMEACAS_ON = threats_n > 0; AMEACAS_TW = threats_n ? TW.data() : nullptr; AMEACAS_H = H; PEOES_ON = peoes;
#ifdef V17_SEM_PEOES
        PEOES_ON = false;   // só para medir o custo da cabeça sem os pares
#endif
    }
    err.clear();
    return true;
}

bool Network::read(std::istream& f, std::string& err, bool allow_v12) {
    const u16 endian = 1;
    if (*reinterpret_cast<const u8*>(&endian) != 1) { err = "rede exige little-endian"; return false; }
    char magic[4] = {};
    f.read(magic, 4);
    if (!f) { err = "cabeçalho truncado"; return false; }
    u32 inputs = 0, hidden = 0, nb = 1, flags = 0, kb = 0, mir = 0;
    u8 bmap[64] = {};
    float sc = 400.0f;
    std::string m(magic, 4);
    if (m == "XZ15" || m == "XZ16" || m == "XZ17") {
        const bool xz17 = m == "XZ17", xz16 = m == "XZ16" || xz17;
        // cabeçalho: versão, H, baldes do rei, baldes de saída, L1, L2, escala (f32), mapa dos baldes do rei [32] (u8,
        // casas a-d de cada fila, como o ChessBucketsMirrored do Bullet); depois o quantised.bin do Bullet sem enchimento.
        u32 version = 0, hh = 0, kz = 0, ob = 0, l1 = 0, l2 = 0;
        for (u32* p : {&version, &hh, &kz, &ob, &l1, &l2}) f.read((char*)p, 4);
        f.read((char*)&sc, 4);
        u8 layout[32] = {};
        f.read((char*)layout, 32);
        if (!f || version != 1 || hh < 64 || hh > u32(NNUE_MAX_H) || hh % 64 || kz < 1 || kz > 64 || ob < 1 || ob > 8 ||
            !((l1 == 16 && l2 == 32) || (xz17 && l1 == 32 && l2 == 64)) || !(sc > 0)) { err = "XZ15: cabeçalho/dimensões inválidos"; return false; }
        for (u8 x : layout) if (x >= kz) { err = "XZ15: mapa de baldes inválido"; return false; }
        u32 tn = 0;
        if (xz16) { f.read((char*)&tn, 4); if (!f || tn != u32(xz17 ? AMEACAS_TOTAL : AMEACAS_N)) { err = "XZ16: número de ameaças inválido"; return false; } }
        const bool grande = xz17 && l1 == 32;   // XZ17 com a cabeça grande; XZ17 com L1 16 = cabeça da V15/V16 + pares de peões
        const u32 l2in = grande ? 2 * l1 : l1;   // cabeça grande: a L2 recebe as duas activações da L1
        const size_t in = size_t(768) * kz;
        W.resize(in * hh); B.resize(hh); V1W.resize(size_t(ob) * l1 * hh);
        std::vector<float> b1(ob * l1), w2(size_t(ob) * l2 * l2in), b2(ob * l2), w3(ob * l2), b3(ob);
        auto read_vec = [&](auto& v) { f.read((char*)v.data(), v.size() * sizeof(v[0])); };
        read_vec(W); read_vec(B); read_vec(V1W); read_vec(b1); read_vec(w2); read_vec(b2); read_vec(w3); read_vec(b3);
        std::vector<i16> tw;
        if (xz16) { tw.resize(size_t(tn) * hh); read_vec(tw); }
        if (!f) { err = "XZ15: pesos truncados"; return false; }
        V1K.assign(size_t(ob) * l1, float(512.0 / (65025.0 * 64.0))); pair_rnd = 0;
        if (f.peek() != std::char_traits<char>::eof()) {   // 13/11: trailer opcional «L1K1» + ob·l1 floats (escala da L1 por neurónio)
            char tm[4] = {0, 0, 0, 0}; f.read(tm, 4);
            if (!f || std::string(tm, 4) != "L1K1") { err = "XZ15: sobram bytes"; return false; }
            f.read((char*)V1K.data(), V1K.size() * sizeof(float));
            if (!f || f.peek() != std::char_traits<char>::eof()) { err = "XZ15: trailer L1K1 inválido"; return false; }
            for (float k : V1K) if (!(k > 0.0f && k < 1.0f)) { err = "XZ15: escala L1 inválida"; return false; }
            pair_rnd = 256;   // rede nova (L1K1): produto pairwise arredondado
        }
        // Sem transbordo do acumulador int16: no máximo 32 peças por perspectiva, logo |v| <= |viés| + 32·max|coluna|.
        for (u32 c = 0; c < hh; c++) {
            int mx = 0;
            for (size_t e = 0; e < in; e++) mx = std::max(mx, std::abs(int(W[e * hh + c])));
            if (std::abs(int(B[c])) + 32 * mx > 32767) { err = "XZ15: o acumulador transbordaria"; return false; }
        }
        V1B = b1; V2B = b2; V3W = w3; V3B = b3;
        {   // L1 esparsa (09/11): os l1 pesos de cada entrada agrupados por blocos de 4 entradas, um bloco = 4·l1 bytes seguidos
            const size_t nblk = hh / 4;
            V1S.assign(size_t(ob) * nblk * 4 * l1, 0);
            for (u32 bk = 0; bk < ob; bk++)
                for (size_t blk = 0; blk < nblk; blk++)
                    for (u32 n = 0; n < l1; n++)
                        for (int k = 0; k < 4; k++)
                            V1S[((size_t(bk) * nblk + blk) * l1 + n) * 4 + k] = V1W[(size_t(bk) * l1 + n) * hh + blk * 4 + k];
        }
        V2T.assign(w2.size(), 0.0f);   // [balde][l2][l2in] -> [balde][l2in][l2]: a L2 vectoriza-se pelas saídas
        for (u32 b = 0; b < ob; b++)
            for (u32 m = 0; m < l2; m++)
                for (u32 n = 0; n < l2in; n++) V2T[(size_t(b) * l2in + n) * l2 + m] = w2[(size_t(b) * l2 + m) * l2in + n];
        H = int(hh); buckets = int(ob); king_zones = int(kz); threat_flags = 0; screlu = false; scale = sc;
        mirror = true; v15 = true; v17 = grande; peoes = xz17;
        threats_n = int(tn); TW = std::move(tw); threats_i16 = false; tmax = 0;
        if (threats_n) {
            // soma das colunas em i16 modular é exacta se |viés| + 32·max|PSQ| + n·max|coluna de ameaça/par| <= 32767:
            // tmax = maior n que serve em todos os canais (a avaliação usa o caminho de 32 bits acima disso)
            int nmax = 1024;
            for (u32 c = 0; c < hh; c++) {
                int mp = 0, mt = 0;
                for (size_t e = 0; e < in; e++) mp = std::max(mp, std::abs(int(W[e * hh + c])));
                for (size_t e = 0; e < size_t(threats_n); e++) mt = std::max(mt, std::abs(int(TW[e * hh + c])));
                const int folga = 32767 - std::abs(int(B[c])) - 32 * mp;
                nmax = std::min(nmax, folga < 0 ? -1 : (mt ? folga / mt : 1024));
            }
            tmax = std::max(nmax, 0);
            threats_i16 = nmax >= 64;
            int mx = 0;
            for (i16 w : TW) mx = std::max(mx, std::abs(int(w)));
            TW8.clear();
            if (mx <= 127) { TW8.resize(TW.size()); for (size_t i = 0; i < TW.size(); i++) TW8[i] = int8_t(TW[i]); }
        } else TW8.clear();
        for (int s = 0; s < 64; s++) bucket_of[s] = layout[(s / 8) * 4 + std::min(s % 8, 7 - s % 8)];
        W2.clear(); B2.assign(buckets, 0); TD.clear(); w2_small = false;
        return true;
    }
    if (m == "XZ12") {
        if (!allow_v12) { err = "XZ12: base aninhada inválida"; return false; }
        u32 version = 0, base_size = 0, pair_inputs = 0, ph = 0, mh = 0, reserved = 0;
        for (u32* p : {&version, &base_size, &pair_inputs, &ph, &mh, &reserved}) f.read((char*)p, 4);
        if (!f || version != 1 || reserved || base_size < 16 || base_size > 128u * 1024 * 1024 ||
            pair_inputs != NNUE_PAIR_INPUTS || ph < 1 || ph > NNUE_MAX_PAIR_H || mh < 1 || mh > NNUE_MAX_MIX_H) {
            err = "XZ12: cabeçalho/dimensões inválidos"; return false;
        }
        std::string bytes(base_size, '\0');
        f.read(bytes.data(), base_size);
        if (!f) { err = "XZ12: base truncada"; return false; }
        std::istringstream base(bytes, std::ios::in | std::ios::binary);
        if (!read(base, err, false)) return false;
        if (threat_flags || !screlu) { err = "XZ12: base exige SCReLU sem flags de ameaça"; return false; }
        pair_h = int(ph); mix_h = int(mh);
        PW.resize(size_t(NNUE_PAIR_INPUTS) * ph); PB.resize(ph);
        MW.resize(size_t(mh) * (2 * H + 2 * ph)); MB.resize(mh);
        RW.resize(size_t(buckets) * mh); RB.resize(buckets);
        auto read_vec = [&](auto& v) { f.read((char*)v.data(), v.size() * sizeof(v[0])); };
        read_vec(PW); read_vec(PB); read_vec(MW); read_vec(MB); read_vec(RW); read_vec(RB);
        if (!f) { err = "XZ12: pesos truncados"; return false; }
        if (f.peek() != std::char_traits<char>::eof()) { err = "XZ12: sobram bytes"; return false; }
        const int width = 2 * H + 2 * pair_h;
        mix_stride = (width + 15) & ~15;
        MW8.assign(size_t(mix_h) * mix_stride, 0);
        MW_extra.resize(mix_h);
        for (int h = 0; h < mix_h; h++) for (int i = 0; i < width; i++) {
            const int w = MW[size_t(h) * width + i];
            const int low = std::clamp(w, -128, 127);
            MW8[size_t(h) * mix_stride + i] = int8_t(low);
            if (w != low) MW_extra[h].push_back({i, i16(w - low)});
        }
        // Mesmo os 8128 pares possíveis de 128 tokens, todos com peso extremo,
        // cabem em int32 (266371072 + viés int16). Posições legais têm <=120.
        static_assert(i64(NNUE_PAIR_INPUTS + 1) * 32768 < INT32_MAX, "limite dos pares");
        for (i16 w : RW) correction_nonzero |= w != 0;
        for (i32 b : RB) correction_nonzero |= b != 0;
        return true;
    }
    if (m == "XZ07") {
        if (!allow_v12) { err = "XZ07: base aninhada inválida"; return false; }
        u32 version = 0, base_size = 0, l1 = 0, l2 = 0, reserved = 0;
        for (u32* p : {&version, &base_size, &l1, &l2, &reserved}) f.read((char*)p, 4);
        if (!f || version != 1 || reserved || base_size < 16 || base_size > 128u * 1024 * 1024 || l1 < 1 || l1 > 64 || l2 < 1 || l2 > 64) {
            err = "XZ07: cabeçalho/dimensões inválidos"; return false;
        }
        std::string bytes(base_size, '\0');
        f.read(bytes.data(), base_size);
        if (!f) { err = "XZ07: base truncada"; return false; }
        std::istringstream base(bytes, std::ios::in | std::ios::binary);
        if (!read(base, err, false)) return false;
        if (threat_flags || !screlu || pair_h) { err = "XZ07: base exige SCReLU sem ameaças nem pares"; return false; }
        mlp1 = int(l1); mlp2 = int(l2);
        const int width = 2 * H;
        mlp_stride = (width + 63) & ~63;
        std::vector<int8_t> raw(size_t(buckets) * mlp1 * width);
        MB1.resize(size_t(buckets) * mlp1); M2.resize(size_t(buckets) * mlp2 * mlp1); MB2.resize(size_t(buckets) * mlp2);
        M3.resize(size_t(buckets) * mlp2); MB3.resize(buckets);
        f.read((char*)raw.data(), raw.size());
        auto read_f = [&](std::vector<float>& v) { f.read((char*)v.data(), v.size() * sizeof(float)); };
        read_f(MB1); read_f(M2); read_f(MB2); read_f(M3); read_f(MB3);
        if (!f) { err = "XZ07: pesos truncados"; return false; }
        if (f.peek() != std::char_traits<char>::eof()) { err = "XZ07: sobram bytes"; return false; }
        for (float x : MB1) if (!std::isfinite(x)) { err = "XZ07: valores inválidos"; return false; }
        M1.assign(size_t(buckets) * mlp1 * mlp_stride, 0);
        for (size_t r = 0; r < size_t(buckets) * mlp1; r++)
            std::memcpy(&M1[r * mlp_stride], &raw[r * width], width);
        if (mlp1 == 16 && mlp2 == 32) {
            M2t.assign(size_t(buckets) * 16 * 32, 0.0f);
            for (int bk = 0; bk < int(buckets); bk++)
                for (int k = 0; k < 32; k++) for (int j = 0; j < 16; j++)
                    M2t[(size_t(bk) * 16 + j) * 32 + k] = M2[(size_t(bk) * 32 + k) * 16 + j];
        }
        if (mlp1 == 16 && width % 4 == 0) {
            const int nblk = width / 4;
            M1b.assign(size_t(buckets) * nblk * 64, 0);
            for (int bk = 0; bk < int(buckets); bk++)
                for (int blk = 0; blk < nblk; blk++)
                    for (int j = 0; j < 16; j++)
                        for (int k = 0; k < 4; k++)
                            M1b[((size_t(bk) * nblk + blk) * 16 + j) * 4 + k] = raw[(size_t(bk) * 16 + j) * width + blk * 4 + k];
        }
        return true;
    }
    if (m == "XZ02" || m == "XZ03") {
        if (m == "XZ03") { err = "rede residual (XZ03): só redes puras"; return false; }
        f.read((char*)&inputs, 4); f.read((char*)&hidden, 4); f.read((char*)&sc, 4);
    } else if (m == "XZ04" || m == "XZ06") {
        f.read((char*)&inputs, 4); f.read((char*)&hidden, 4); f.read((char*)&sc, 4);
        f.read((char*)&nb, 4); f.read((char*)&flags, 4);
        if (flags & 1) { err = "rede residual (bandeira 1): não suportada"; return false; }
        if (m == "XZ06") { f.read((char*)&kb, 4); f.read((char*)&mir, 4); f.read((char*)bmap, 64); }
    } else { err = "formato desconhecido"; return false; }
    if (!f) { err = "cabeçalho truncado"; return false; }
    if (!std::isfinite(sc) || sc <= 0 || flags & ~3u) { err = "escala/bandeiras inválidas"; return false; }
    // entradas = 768 x baldes do rei [+ 5 sinais globais de ameaça: peão/cavalo/bispo/torre/dama atacado]
    u32 nextra = inputs % 768;
    if (m != "XZ06") {
        // formatos antigos: 1 balde, ou 64 com balde = casa do rei; nunca espelho
        kb = inputs / 768;
        if (kb != 1 && kb != 64) { err = "dimensões não suportadas"; return false; }
        for (int s = 0; s < 64; s++) bmap[s] = u8(kb == 64 ? s : 0);
    } else {
        if (kb < 1 || kb > 64 || mir > 1 || inputs / 768 != kb) { err = "XZ06: baldes do rei inválidos"; return false; }
        // com espelho só se consultam as colunas a-d do mapa; sem espelho, as 64 casas
        for (int s = 0; s < 64; s++)
            if ((!mir || (s & 7) < 4) && bmap[s] >= kb) { err = "XZ06: mapa aponta para balde inexistente"; return false; }
    }
    if ((nextra != 0 && nextra != NNUE_THREAT_FLAGS) || hidden == 0 || hidden > NNUE_MAX_H || hidden % 16 || nb < 1 || nb > 32) {
        err = "dimensões não suportadas"; return false;
    }
    const u32 kzones = kb;
    std::vector<i16> raw(size_t(hidden) * inputs);
    std::vector<i16> b(hidden), w2(size_t(nb) * 2 * hidden);
    std::vector<i32> b2(nb);
    f.read((char*)raw.data(), raw.size() * 2);
    f.read((char*)b.data(), b.size() * 2);
    f.read((char*)w2.data(), w2.size() * 2);
    f.read((char*)b2.data(), b2.size() * 4);
    if (!f) { err = "ficheiro truncado"; return false; }
    if (f.peek() != std::char_traits<char>::eof()) { err = "sobram bytes: outra arquitectura"; return false; }
    // o acumulador de 16 bits não pode transbordar: pior caso por neurónio = viés + (32 + sinais) maiores do mesmo sinal
    for (u32 i = 0; i < hidden; i++) {
        std::vector<int> col(inputs);
        for (u32 e = 0; e < inputs; e++) col[e] = raw[size_t(i) * inputs + e];
        std::sort(col.begin(), col.end());
        long hi = b[i], lo = b[i];
        for (int k = 0; k < 32 + int(nextra); k++) { if (col[inputs - 1 - k] > 0) hi += col[inputs - 1 - k]; if (col[k] < 0) lo += col[k]; }
        if (hi > 32767 || lo < -32768) { err = "o acumulador transbordaria"; return false; }
    }
    W.assign(size_t(inputs) * hidden, 0);
    for (u32 i = 0; i < hidden; i++)
        for (u32 e = 0; e < inputs; e++) W[size_t(e) * hidden + i] = raw[size_t(i) * inputs + e];
    B = b; W2 = w2; B2 = b2;
    H = int(hidden); buckets = int(nb); king_zones = int(kzones); threat_flags = int(nextra); screlu = (flags & 2) != 0; scale = sc;
    mirror = mir != 0;
    std::memcpy(bucket_of, bmap, 64);
    w2_small = true;
    for (i16 x : W2) if (x > 258 || x < -258) { w2_small = false; break; }   // 127·258 = 32766
    // ameaças: a soma das colunas de cada combinação, pré-calculada. Soma modular de 16 bits, como a do
    // acumulador: v + Σcolunas dá o mesmo valor somado de uma vez ou coluna a coluna.
    TD.clear();
    if (threat_flags) {
        static_assert(NNUE_THREAT_FLAGS == 5, "a tabela tem 1 << 5 linhas");
        const size_t base = size_t(768) * king_zones;
        TD.assign(size_t(32) * H, 0);
        for (int m = 1; m < 32; m++)
            for (int i = 0; i < NNUE_THREAT_FLAGS; i++)
                if (m >> i & 1)
                    for (int h = 0; h < H; h++)
                        TD[size_t(m) * H + h] = i16(TD[size_t(m) * H + h] + W[(base + i) * H + h]);
    }
    return true;
}

int threat_flag_bits(const Position& pos) {
    static constexpr PieceType T[NNUE_THREAT_FLAGS] = {PAWN, KNIGHT, BISHOP, ROOK, QUEEN};
    int bits = 0;
    for (int c = 0; c < 2; c++) {
        const u64 att = pos.attacks_by(~Color(c));
        for (int i = 0; i < NNUE_THREAT_FLAGS; i++)
            if (pos.pieces(Color(c), T[i]) & att) bits |= 1 << (c * NNUE_THREAT_FLAGS + i);
    }
    return bits;
}

static inline void add_col(i16* __restrict a, const i16* __restrict w, int H) { for (int i = 0; i < H; i++) a[i] += w[i]; }
static inline void sub_col(i16* __restrict a, const i16* __restrict w, int H) { for (int i = 0; i < H; i++) a[i] -= w[i]; }

void NNUE::update_pawns(const Position& pos) {
    const int P = NET.pair_h;
    const u64 now[2] = {pos.pieces(WHITE, PAWN), pos.pieces(BLACK, PAWN)};
    if (pawns.valid && pawns.bb[0] == now[0] && pawns.bb[1] == now[1]) return;
    auto cache_index = [](u64 white, u64 black) {
        u64 key = (white ^ ((black << 1) | (black >> 63))) * 0x9e3779b97f4a7c15ULL;
        return unsigned((key ^ (key >> 32)) & 31);
    };
    auto copy = [&](PawnAccumulator& dst, const PawnAccumulator& src) {
        for (int c = 0; c < 2; c++) {
            std::memcpy(dst.v[c], src.v[c], size_t(P) * sizeof(i32));
            dst.bb[c] = src.bb[c];
        }
        dst.valid = true;
    };
    // O hash só escolhe a entrada; os dois bitboards confirmam a identidade.
    // Guardar primeiro faz de uma colisão apenas uma cache miss.
    if (pawns.valid) copy(pawn_cache[cache_index(pawns.bb[0], pawns.bb[1])], pawns);
    const PawnAccumulator& cached = pawn_cache[cache_index(now[0], now[1])];
    if (cached.valid && cached.bb[0] == now[0] && cached.bb[1] == now[1]) {
        copy(pawns, cached);
        return;
    }
    if (!pawns.valid) {
        for (int c = 0; c < 2; c++) {
            pawns.bb[c] = 0;
            for (int h = 0; h < P; h++) pawns.v[c][h] = NET.PB[h];
        }
        pawns.valid = true;
    }
    if (pawns.bb[0] == now[0] && pawns.bb[1] == now[1]) return;
    // Retirar antes de inserir: cada par alterado entra/sai exactamente uma vez.
    // A identidade é comparada pelos dois bitboards, sem depender de um hash.
    auto change = [&](Color color, int square, int sign) {
        for (int c = 0; c < 2; c++) {
            const Color perspective = Color(c);
            const int a = pawn_token(perspective, color, square);
            for (int other = 0; other < 2; other++) {
                u64 bb = pawns.bb[other];
                while (bb) {
                    const int b = pawn_token(perspective, Color(other), pop_lsb(bb));
                    const i16* w = &NET.PW[size_t(pawn_pair_index(a, b)) * P];
                    for (int h = 0; h < P; h++) pawns.v[c][h] += sign * int(w[h]);
                }
            }
        }
    };
    for (int c = 0; c < 2; c++) {
        u64 rem = pawns.bb[c] & ~now[c];
        while (rem) {
            int sq = pop_lsb(rem);
            pawns.bb[c] &= ~bb(sq);
            change(Color(c), sq, -1);
        }
    }
    for (int c = 0; c < 2; c++) {
        u64 add = now[c] & ~pawns.bb[c];
        while (add) {
            int sq = pop_lsb(add);
            change(Color(c), sq, 1);
            pawns.bb[c] |= bb(sq);
        }
    }
}

// Entradas em [0,127], pesos int16 completos. Cada janela de 256 produtos
// soma no máximo 256*127*32768=1065353216: int32 seguro, redução final int64.
static inline i64 mix_dot(const i16* x, const i16* w, int n) {
    i64 total = 0;
    int i = 0;
#if defined(__ARM_NEON)
    while (i + 8 <= n) {
        const int end = std::min(n & ~7, i + 256);
        int32x4_t sum = vdupq_n_s32(0);
        for (; i < end; i += 8) {
            const int16x8_t a = vld1q_s16(x + i), b = vld1q_s16(w + i);
            sum = vmlal_s16(sum, vget_low_s16(a), vget_low_s16(b));
            sum = vmlal_high_s16(sum, a, b);
        }
        total += vaddvq_s32(sum);
    }
#elif defined(__AVX2__)
    while (i + 16 <= n) {
        const int end = std::min(n & ~15, i + 256);
        __m256i sum = _mm256_setzero_si256();
        for (; i < end; i += 16)
            sum = _mm256_add_epi32(sum, _mm256_madd_epi16(
                _mm256_loadu_si256((const __m256i*)(x + i)),
                _mm256_loadu_si256((const __m256i*)(w + i))));
        alignas(32) i32 lanes[8];
        _mm256_store_si256((__m256i*)lanes, sum);
        for (int lane = 0; lane < 8; lane++) total += lanes[lane];
    }
#endif
    for (; i < n; i++) total += i64(x[i]) * w[i];
    return total;
}

#if defined(__ARM_FEATURE_DOTPROD)
static inline i64 mix_dot8(const int8_t* x, const int8_t* w, int n) {
    // n <= 2176, |x| <=127, |w| <=128: soma total <=35373056.
    int32x4_t a = vdupq_n_s32(0), b = a, c = a, d = a;
    int i = 0;
    for (; i + 64 <= n; i += 64) {
        a = vdotq_s32(a, vld1q_s8(x+i), vld1q_s8(w+i));
        b = vdotq_s32(b, vld1q_s8(x+i+16), vld1q_s8(w+i+16));
        c = vdotq_s32(c, vld1q_s8(x+i+32), vld1q_s8(w+i+32));
        d = vdotq_s32(d, vld1q_s8(x+i+48), vld1q_s8(w+i+48));
    }
    for (; i < n; i += 16) a = vdotq_s32(a, vld1q_s8(x+i), vld1q_s8(w+i));
    return vaddvq_s32(vaddq_s32(vaddq_s32(a,b),vaddq_s32(c,d)));
}
#endif

// Produto de q (0..127, int8) por pesos int8, n múltiplo de 64. Soma <= 2H*127*128: int32 seguro.
static inline int dot_q8(const int8_t* x, const int8_t* w, int n) {
#if defined(__ARM_FEATURE_DOTPROD)
    int32x4_t a = vdupq_n_s32(0), b = a, c = a, d = a;
    for (int i = 0; i < n; i += 64) {
        a = vdotq_s32(a, vld1q_s8(x + i), vld1q_s8(w + i));
        b = vdotq_s32(b, vld1q_s8(x + i + 16), vld1q_s8(w + i + 16));
        c = vdotq_s32(c, vld1q_s8(x + i + 32), vld1q_s8(w + i + 32));
        d = vdotq_s32(d, vld1q_s8(x + i + 48), vld1q_s8(w + i + 48));
    }
    return vaddvq_s32(vaddq_s32(vaddq_s32(a, b), vaddq_s32(c, d)));
#elif defined(__AVX2__)
    const __m256i ones = _mm256_set1_epi16(1);
    __m256i s = _mm256_setzero_si256();
    for (int i = 0; i < n; i += 32) {
        // u8 (0..127) x s8: cada par soma no máximo 2*127*128 = 32512 < 32767, sem saturação
        __m256i p = _mm256_maddubs_epi16(_mm256_loadu_si256((const __m256i*)(x + i)), _mm256_loadu_si256((const __m256i*)(w + i)));
        s = _mm256_add_epi32(s, _mm256_madd_epi16(p, ones));
    }
    __m128i r = _mm_add_epi32(_mm256_castsi256_si128(s), _mm256_extracti128_si256(s, 1));
    r = _mm_add_epi32(r, _mm_shuffle_epi32(r, 0x4e)); r = _mm_add_epi32(r, _mm_shuffle_epi32(r, 0xb1));
    return _mm_cvtsi128_si32(r);
#else
    int t = 0; for (int i = 0; i < n; i++) t += int(x[i]) * w[i]; return t;
#endif
}

// Cabeça escondida XZ07: q = floor(clamp(v,0,127)^2/127) (o mesmo arredondamento da XZ12), L1 int8, L2/L3 float.
// Cabeça V15 (XZ15). L1 inteira e exacta em qualquer caminho; L1->L2->L3 em float32 com multiplicação e soma
// separadas, cada saída pela ordem fixa das entradas (a referência prova_v15.py faz a mesma conta em np.float32).
// Perfil de 02/11: a primeira versão (uma cadeia de vdot por neurónio, L2/L3 em double escalar) gastava 43 % da pesquisa.
// L1 esparsa (09/11): para cada máscara de 8 blocos, as posições dos bits a 1 (i) e quantos são (n)
static const struct NzLut {
    u16 i[256][8]; u8 n[256];
    NzLut() {
        for (int m = 0; m < 256; m++) {
            int c = 0;
            for (int b = 0; b < 8; b++) i[m][b] = 0;
            for (int b = 0; b < 8; b++) if (m >> b & 1) i[m][c++] = u16(b);
            n[m] = u8(c);
        }
    }
} NZL;

// Entrada da L1 (pairwise, comum às cabeças V15/V16/V17): x[lado·H/2 + j] = clamp(a_j,0,255)·clamp(a_{j+H/2},0,255) >> 9,
// com a soma das ameaças/pares T (i16 modular) quando existe. Inteiros: exacta em qualquer caminho.
static inline void entrada_l1(const Accumulator& a, Color us, const ThreatAcc* T, int8_t* x) {
    const int H = NET.H, half = H / 2;
    const u16 PAIR_RND = u16(NET.pair_rnd);   // 13/11: 0 (corta) ou 256 (arredonda; só com o trailer L1K1)
    for (int side = 0; side < 2; side++) {
        const i16* v = a.v[side ? ~us : us];
        int8_t* o = x + side * half;
        int j = 0;
#if defined(__ARM_NEON)
        const int16x8_t zero = vdupq_n_s16(0), top = vdupq_n_s16(255);
        if (T) {
            // V16: acumulador PSQ + soma das ameaças (i16 modular, igual a somar antes) directamente na entrada da cabeça
            const i16* tv = T->v[side ? ~us : us];
            for (; j + 8 <= half; j += 8) {
                const int16x8_t pa = vaddq_s16(vld1q_s16(v + j), vld1q_s16(tv + j));
                const int16x8_t qa = vaddq_s16(vld1q_s16(v + half + j), vld1q_s16(tv + half + j));
                const uint16x8_t p = vreinterpretq_u16_s16(vminq_s16(vmaxq_s16(pa, zero), top));
                const uint16x8_t q = vreinterpretq_u16_s16(vminq_s16(vmaxq_s16(qa, zero), top));
                vst1_s8(o + j, vreinterpret_s8_u8(vmovn_u16(vshrq_n_u16(vaddq_u16(vmulq_u16(p, q), vdupq_n_u16(PAIR_RND)), 9))));
            }
        }
        for (; j + 8 <= half; j += 8) {
            const uint16x8_t p = vreinterpretq_u16_s16(vminq_s16(vmaxq_s16(vld1q_s16(v + j), zero), top));
            const uint16x8_t q = vreinterpretq_u16_s16(vminq_s16(vmaxq_s16(vld1q_s16(v + half + j), zero), top));
            vst1_s8(o + j, vreinterpret_s8_u8(vmovn_u16(vshrq_n_u16(vaddq_u16(vmulq_u16(p, q), vdupq_n_u16(PAIR_RND)), 9))));   // 255·255 = 65025 cabe em u16
        }
#elif defined(__AVX2__)
        {
            // 07/11: caminho x86. (p·q) < 65536: mullo dá os 16 bits certos e o deslocamento lógico >> 9 é exacto.
            const __m256i zero = _mm256_setzero_si256(), top = _mm256_set1_epi16(255);
            const i16* tv0 = T ? T->v[side ? ~us : us] : nullptr;
            for (; j + 32 <= half; j += 32) {
                __m256i r[2];
                for (int u = 0; u < 2; u++) {
                    __m256i pa = _mm256_loadu_si256((const __m256i*)(v + j + 16 * u));
                    __m256i qa = _mm256_loadu_si256((const __m256i*)(v + half + j + 16 * u));
                    if (tv0) {
                        pa = _mm256_add_epi16(pa, _mm256_loadu_si256((const __m256i*)(tv0 + j + 16 * u)));
                        qa = _mm256_add_epi16(qa, _mm256_loadu_si256((const __m256i*)(tv0 + half + j + 16 * u)));
                    }
                    const __m256i pc = _mm256_min_epi16(_mm256_max_epi16(pa, zero), top);
                    const __m256i qc = _mm256_min_epi16(_mm256_max_epi16(qa, zero), top);
                    r[u] = _mm256_srli_epi16(_mm256_add_epi16(_mm256_mullo_epi16(pc, qc), _mm256_set1_epi16(PAIR_RND)), 9);
                }
                _mm256_storeu_si256((__m256i*)(o + j), _mm256_permute4x64_epi64(_mm256_packus_epi16(r[0], r[1]), 0xd8));
            }
        }
#endif
        const i16* tv = T ? T->v[side ? ~us : us] : nullptr;
        for (; j < half; j++) {
            const i16 vp = tv ? i16(v[j] + tv[j]) : v[j], vq = tv ? i16(v[half + j] + tv[half + j]) : v[half + j];
            const int p = std::clamp(int(vp), 0, 255), q = std::clamp(int(vq), 0, 255);
            o[j] = int8_t((p * q + PAIR_RND) >> 9);
        }
    }
}

double NNUE::v15_head(const Accumulator& a, Color us, int bucket, const ThreatAcc* T) {
#if defined(__clang__)
#pragma clang fp contract(off)
#endif
    const int H = NET.H, half = H / 2;
    alignas(64) int8_t x[NNUE_MAX_H];
    entrada_l1(a, us, T, x);
#ifdef V16_DUMPX
    // 09/11 (ideia 4 do Álvaro): amostra 1 em 32 entradas da L1 (bytes pairwise) para medir a densidade por blocos de 4
    {
        static FILE* fx = nullptr; static long long nx = 0;
        if (!fx) { const char* p = std::getenv("V16_DUMPX"); fx = p ? std::fopen(p, "ab") : nullptr; }
        if (fx && (nx++ & 31) == 0) { std::fwrite(x, 1, size_t(H), fx); std::fputc(bucket, fx); }
    }
#endif
    alignas(32) i32 s[16];   // 32: o AVX2 guarda com store alinhado
#if defined(__ARM_FEATURE_DOTPROD) && !defined(V16_L1_DENSA)
    // 09/11 (ideia 4 do Álvaro): L1 esparsa — só os blocos de 4 entradas com algum byte não nulo (S2: 17 % dos bytes,
    // 52 % dos blocos na ordem original; 39 % com a rede permutada V16-S2p). Lista dos blocos por máscara NEON + tabela
    // (sem saltos por bloco); depois 4 vdot por bloco em 2 conjuntos de acumuladores. Somas inteiras: o resultado é o
    // mesmo do denso bit a bit, em qualquer ordem dos canais.
    {
        const int nblk = H / 4;
        alignas(16) u16 nz[NNUE_MAX_H / 4 + 16];
        int nnz = 0;
        static const uint8x16_t bits = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
        const uint8_t* xb = reinterpret_cast<const uint8_t*>(x);
        for (int g = 0; g < nblk; g += 16) {
            const uint8_t* xp = xb + g * 4;
            const uint32x4_t c0 = vreinterpretq_u32_u8(vld1q_u8(xp)), c1 = vreinterpretq_u32_u8(vld1q_u8(xp + 16));
            const uint32x4_t c2 = vreinterpretq_u32_u8(vld1q_u8(xp + 32)), c3 = vreinterpretq_u32_u8(vld1q_u8(xp + 48));
            const uint16x8_t m01 = vcombine_u16(vmovn_u32(vtstq_u32(c0, c0)), vmovn_u32(vtstq_u32(c1, c1)));
            const uint16x8_t m23 = vcombine_u16(vmovn_u32(vtstq_u32(c2, c2)), vmovn_u32(vtstq_u32(c3, c3)));
            const uint8x16_t m = vandq_u8(vcombine_u8(vmovn_u16(m01), vmovn_u16(m23)), bits);
            const unsigned lo = vaddv_u8(vget_low_u8(m)), hi = vaddv_u8(vget_high_u8(m));
            vst1q_u16(nz + nnz, vaddq_u16(vld1q_u16(NZL.i[lo]), vdupq_n_u16(u16(g)))); nnz += NZL.n[lo];
            vst1q_u16(nz + nnz, vaddq_u16(vld1q_u16(NZL.i[hi]), vdupq_n_u16(u16(g + 8)))); nnz += NZL.n[hi];
        }
        const int8_t* wb = &NET.V1S[size_t(bucket) * nblk * 64];
        int32x4_t a0 = vdupq_n_s32(0), a1 = a0, a2 = a0, a3 = a0, c0 = a0, c1 = a0, c2 = a0, c3 = a0;
        int t = 0;
        for (; t + 2 <= nnz; t += 2) {
            u32 q0, q1;
            std::memcpy(&q0, xb + 4 * nz[t], 4); std::memcpy(&q1, xb + 4 * nz[t + 1], 4);
            const int8x16_t x0 = vreinterpretq_s8_u32(vdupq_n_u32(q0)), x1 = vreinterpretq_s8_u32(vdupq_n_u32(q1));
            const int8_t* w0 = wb + size_t(nz[t]) * 64; const int8_t* w1 = wb + size_t(nz[t + 1]) * 64;
            a0 = vdotq_s32(a0, vld1q_s8(w0), x0); a1 = vdotq_s32(a1, vld1q_s8(w0 + 16), x0);
            a2 = vdotq_s32(a2, vld1q_s8(w0 + 32), x0); a3 = vdotq_s32(a3, vld1q_s8(w0 + 48), x0);
            c0 = vdotq_s32(c0, vld1q_s8(w1), x1); c1 = vdotq_s32(c1, vld1q_s8(w1 + 16), x1);
            c2 = vdotq_s32(c2, vld1q_s8(w1 + 32), x1); c3 = vdotq_s32(c3, vld1q_s8(w1 + 48), x1);
        }
        if (t < nnz) {
            u32 q0; std::memcpy(&q0, xb + 4 * nz[t], 4);
            const int8x16_t x0 = vreinterpretq_s8_u32(vdupq_n_u32(q0));
            const int8_t* w0 = wb + size_t(nz[t]) * 64;
            a0 = vdotq_s32(a0, vld1q_s8(w0), x0); a1 = vdotq_s32(a1, vld1q_s8(w0 + 16), x0);
            a2 = vdotq_s32(a2, vld1q_s8(w0 + 32), x0); a3 = vdotq_s32(a3, vld1q_s8(w0 + 48), x0);
        }
        vst1q_s32(s, vaddq_s32(a0, c0)); vst1q_s32(s + 4, vaddq_s32(a1, c1));
        vst1q_s32(s + 8, vaddq_s32(a2, c2)); vst1q_s32(s + 12, vaddq_s32(a3, c3));
    }
#elif defined(__AVX2__) && !defined(V16_L1_DENSA)
    // 09/11 (velocidade x86): L1 esparsa em AVX2, como a NEON acima. Bloco de 4 entradas não nulo <=> o int32 dos 4 bytes é > 0
    // (bytes em 0..127). Por bloco: os 4 bytes repetidos em 8 lanes × pesos [16 neurónios][4] (64 bytes) -> maddubs (u8×s8, pares
    // <= 2·127·128 sem saturar) -> madd com 1 -> 8+8 somas de 4 produtos. Inteiro: o mesmo resultado do denso em qualquer ordem.
    {
        const int nblk = H / 4;
        alignas(32) u16 nz[NNUE_MAX_H / 4 + 16];
        int nnz = 0;
        const __m256i zero = _mm256_setzero_si256();
        for (int g = 0; g < nblk; g += 8) {
            const __m256i v = _mm256_load_si256(reinterpret_cast<const __m256i*>(x + 4 * g));
            const unsigned m = unsigned(_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpgt_epi32(v, zero))));
            const __m128i ix = _mm_add_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(NZL.i[m])), _mm_set1_epi16(short(g)));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(nz + nnz), ix);
            nnz += NZL.n[m];
        }
        const int8_t* wb = &NET.V1S[size_t(bucket) * nblk * 64];
        const __m256i ones = _mm256_set1_epi16(1);
        __m256i a0 = _mm256_setzero_si256(), a1 = a0, c0 = a0, c1 = a0;
        int t = 0;
        for (; t + 2 <= nnz; t += 2) {
            i32 q0, q1; std::memcpy(&q0, x + 4 * nz[t], 4); std::memcpy(&q1, x + 4 * nz[t + 1], 4);
            const __m256i x0 = _mm256_set1_epi32(q0), x1 = _mm256_set1_epi32(q1);
            const int8_t* w0 = wb + size_t(nz[t]) * 64; const int8_t* w1 = wb + size_t(nz[t + 1]) * 64;
            a0 = _mm256_add_epi32(a0, _mm256_madd_epi16(_mm256_maddubs_epi16(x0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w0))), ones));
            a1 = _mm256_add_epi32(a1, _mm256_madd_epi16(_mm256_maddubs_epi16(x0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w0 + 32))), ones));
            c0 = _mm256_add_epi32(c0, _mm256_madd_epi16(_mm256_maddubs_epi16(x1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w1))), ones));
            c1 = _mm256_add_epi32(c1, _mm256_madd_epi16(_mm256_maddubs_epi16(x1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w1 + 32))), ones));
        }
        if (t < nnz) {
            i32 q0; std::memcpy(&q0, x + 4 * nz[t], 4);
            const __m256i x0 = _mm256_set1_epi32(q0);
            const int8_t* w0 = wb + size_t(nz[t]) * 64;
            a0 = _mm256_add_epi32(a0, _mm256_madd_epi16(_mm256_maddubs_epi16(x0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w0))), ones));
            a1 = _mm256_add_epi32(a1, _mm256_madd_epi16(_mm256_maddubs_epi16(x0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w0 + 32))), ones));
        }
        _mm256_store_si256(reinterpret_cast<__m256i*>(s), _mm256_add_epi32(a0, c0));
        _mm256_store_si256(reinterpret_cast<__m256i*>(s + 8), _mm256_add_epi32(a1, c1));
    }
#else
    // L1: 4 neurónios de cada vez, 2 acumuladores por neurónio (8 cadeias independentes de vdot)
    const int8_t* w = &NET.V1W[size_t(bucket) * 16 * H];
    for (int n0 = 0; n0 < 16; n0 += 4) {
        const int8_t* w0 = w + size_t(n0) * H;
        int k = 0;
#if defined(__ARM_FEATURE_DOTPROD)
        int32x4_t a0 = vdupq_n_s32(0), a1 = a0, a2 = a0, a3 = a0, b0 = a0, b1 = a0, b2 = a0, b3 = a0;
        for (; k + 32 <= H; k += 32) {
            const int8x16_t xa = vld1q_s8(x + k), xb = vld1q_s8(x + k + 16);
            a0 = vdotq_s32(a0, xa, vld1q_s8(w0 + k));          b0 = vdotq_s32(b0, xb, vld1q_s8(w0 + k + 16));
            a1 = vdotq_s32(a1, xa, vld1q_s8(w0 + H + k));      b1 = vdotq_s32(b1, xb, vld1q_s8(w0 + H + k + 16));
            a2 = vdotq_s32(a2, xa, vld1q_s8(w0 + 2 * H + k));  b2 = vdotq_s32(b2, xb, vld1q_s8(w0 + 2 * H + k + 16));
            a3 = vdotq_s32(a3, xa, vld1q_s8(w0 + 3 * H + k));  b3 = vdotq_s32(b3, xb, vld1q_s8(w0 + 3 * H + k + 16));
        }
        s[n0] = vaddvq_s32(vaddq_s32(a0, b0)); s[n0 + 1] = vaddvq_s32(vaddq_s32(a1, b1));
        s[n0 + 2] = vaddvq_s32(vaddq_s32(a2, b2)); s[n0 + 3] = vaddvq_s32(vaddq_s32(a3, b3));
#elif defined(__AVX2__)
        {
            // x ∈ [0,127] (sem sinal), w int8: maddubs soma pares sem saturar (2·127·128 = 32512); madd com 1 passa a 32 bits. Exacto.
            const __m256i ones = _mm256_set1_epi16(1);
            __m256i c0 = _mm256_setzero_si256(), c1 = c0, c2 = c0, c3 = c0;
            for (; k + 32 <= H; k += 32) {
                const __m256i xv = _mm256_load_si256((const __m256i*)(x + k));
                c0 = _mm256_add_epi32(c0, _mm256_madd_epi16(_mm256_maddubs_epi16(xv, _mm256_loadu_si256((const __m256i*)(w0 + k))), ones));
                c1 = _mm256_add_epi32(c1, _mm256_madd_epi16(_mm256_maddubs_epi16(xv, _mm256_loadu_si256((const __m256i*)(w0 + H + k))), ones));
                c2 = _mm256_add_epi32(c2, _mm256_madd_epi16(_mm256_maddubs_epi16(xv, _mm256_loadu_si256((const __m256i*)(w0 + 2 * H + k))), ones));
                c3 = _mm256_add_epi32(c3, _mm256_madd_epi16(_mm256_maddubs_epi16(xv, _mm256_loadu_si256((const __m256i*)(w0 + 3 * H + k))), ones));
            }
            auto hsum = [](__m256i v) {
                __m128i r = _mm_add_epi32(_mm256_castsi256_si128(v), _mm256_extracti128_si256(v, 1));
                r = _mm_add_epi32(r, _mm_shuffle_epi32(r, 0x4e)); r = _mm_add_epi32(r, _mm_shuffle_epi32(r, 0xb1));
                return _mm_cvtsi128_si32(r);
            };
            s[n0] = hsum(c0); s[n0 + 1] = hsum(c1); s[n0 + 2] = hsum(c2); s[n0 + 3] = hsum(c3);
        }
#else
        for (int r = 0; r < 4; r++) s[n0 + r] = 0;
#endif
        for (; k < H; k++)
            for (int r = 0; r < 4; r++) s[n0 + r] += i32(x[k]) * w0[size_t(r) * H + k];
    }
#endif
    alignas(16) float h1[16], h2[32];
    for (int n = 0; n < 16; n++) {
        float t = float(s[n]) * NET.V1K[bucket * 16 + n];   // |s| <= 127·127·1024 < 2^24: a conversão é exacta; escala por neurónio (13/11)
        t = t + NET.V1B[bucket * 16 + n];
        t = std::min(std::max(t, 0.0f), 1.0f);
        h1[n] = t * t;
    }
    const float* w2 = &NET.V2T[size_t(bucket) * 16 * 32];
    const float* b2 = &NET.V2B[size_t(bucket) * 32];
#if defined(__ARM_NEON)
    float32x4_t t2[8];
    for (int q = 0; q < 8; q++) t2[q] = vld1q_f32(b2 + 4 * q);
    for (int n = 0; n < 16; n++) {
        const float32x4_t hn = vdupq_n_f32(h1[n]);
        for (int q = 0; q < 8; q++) t2[q] = vaddq_f32(t2[q], vmulq_f32(vld1q_f32(w2 + n * 32 + 4 * q), hn));
    }
    const float32x4_t z = vdupq_n_f32(0.0f), one = vdupq_n_f32(1.0f);
    for (int q = 0; q < 8; q++) {
        const float32x4_t c = vminq_f32(vmaxq_f32(t2[q], z), one);
        vst1q_f32(h2 + 4 * q, vmulq_f32(c, c));
    }
#elif defined(__AVX2__)
    __m256 t2[4];
    for (int q = 0; q < 4; q++) t2[q] = _mm256_loadu_ps(b2 + 8 * q);
    for (int n = 0; n < 16; n++) {
        const __m256 hn = _mm256_set1_ps(h1[n]);
        for (int q = 0; q < 4; q++) t2[q] = _mm256_add_ps(t2[q], _mm256_mul_ps(_mm256_loadu_ps(w2 + n * 32 + 8 * q), hn));
    }
    const __m256 z = _mm256_setzero_ps(), one = _mm256_set1_ps(1.0f);
    for (int q = 0; q < 4; q++) {
        const __m256 c = _mm256_min_ps(_mm256_max_ps(t2[q], z), one);
        _mm256_storeu_ps(h2 + 8 * q, _mm256_mul_ps(c, c));
    }
#else
    for (int m = 0; m < 32; m++) {
        float t = b2[m];
        for (int n = 0; n < 16; n++) t = t + w2[n * 32 + m] * h1[n];
        t = std::min(std::max(t, 0.0f), 1.0f);
        h2[m] = t * t;
    }
#endif
    float out = NET.V3B[bucket];
    for (int m = 0; m < 32; m++) out = out + NET.V3W[bucket * 32 + m] * h2[m];
    return double(out * float(NET.scale));
}

// Cabeça V17 (XZ17, 09/11/2026), desenho do Stormphrax 8.0.0: L1 int8 768 -> 32 (exacta, inteira); depois float32 com
// multiplicação e soma separadas, cada saída pela ordem fixa das entradas (a referência prova_v17.py faz a mesma conta):
// a = s·K1 + b1; h[n] = clamp(a,0,1), h[32+n] = h[n]² (dupla activação); h3[m] = clamp(b2 + Σ_n w2[m][n]·h[n], 0, 1)
// (n = 0..63 por ordem); saída = b3 + Σ_m w3[m]·(h3[m] + h[m]) (salto sobre a L2), × escala.
double NNUE::v17_head(const Accumulator& a, Color us, int bucket, const ThreatAcc* T) {
#if defined(__clang__)
#pragma clang fp contract(off)
#endif
    constexpr int L1N = 32, L2N = 64;
    const int H = NET.H;
    alignas(64) int8_t x[NNUE_MAX_H];
    entrada_l1(a, us, T, x);
    alignas(16) i32 s[L1N];
#if defined(__ARM_FEATURE_DOTPROD) && !defined(V16_L1_DENSA)
    {
        // L1 esparsa: blocos de 4 entradas com algum byte não nulo; cada bloco = 128 bytes de pesos (32 neurónios × 4)
        const int nblk = H / 4;
        alignas(16) u16 nz[NNUE_MAX_H / 4 + 16];
        int nnz = 0;
        static const uint8x16_t bits = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
        const uint8_t* xb = reinterpret_cast<const uint8_t*>(x);
        for (int g = 0; g < nblk; g += 16) {
            const uint8_t* xp = xb + g * 4;
            const uint32x4_t c0 = vreinterpretq_u32_u8(vld1q_u8(xp)), c1 = vreinterpretq_u32_u8(vld1q_u8(xp + 16));
            const uint32x4_t c2 = vreinterpretq_u32_u8(vld1q_u8(xp + 32)), c3 = vreinterpretq_u32_u8(vld1q_u8(xp + 48));
            const uint16x8_t m01 = vcombine_u16(vmovn_u32(vtstq_u32(c0, c0)), vmovn_u32(vtstq_u32(c1, c1)));
            const uint16x8_t m23 = vcombine_u16(vmovn_u32(vtstq_u32(c2, c2)), vmovn_u32(vtstq_u32(c3, c3)));
            const uint8x16_t m = vandq_u8(vcombine_u8(vmovn_u16(m01), vmovn_u16(m23)), bits);
            const unsigned lo = vaddv_u8(vget_low_u8(m)), hi = vaddv_u8(vget_high_u8(m));
            vst1q_u16(nz + nnz, vaddq_u16(vld1q_u16(NZL.i[lo]), vdupq_n_u16(u16(g)))); nnz += NZL.n[lo];
            vst1q_u16(nz + nnz, vaddq_u16(vld1q_u16(NZL.i[hi]), vdupq_n_u16(u16(g + 8)))); nnz += NZL.n[hi];
        }
        const int8_t* wb = &NET.V1S[size_t(bucket) * nblk * 4 * L1N];
        int32x4_t r[8];
        for (int q = 0; q < 8; q++) r[q] = vdupq_n_s32(0);
        for (int t = 0; t < nnz; t++) {
            u32 q0; std::memcpy(&q0, xb + 4 * nz[t], 4);
            const int8x16_t x0 = vreinterpretq_s8_u32(vdupq_n_u32(q0));
            const int8_t* w0 = wb + size_t(nz[t]) * 4 * L1N;
            r[0] = vdotq_s32(r[0], vld1q_s8(w0), x0);       r[1] = vdotq_s32(r[1], vld1q_s8(w0 + 16), x0);
            r[2] = vdotq_s32(r[2], vld1q_s8(w0 + 32), x0);  r[3] = vdotq_s32(r[3], vld1q_s8(w0 + 48), x0);
            r[4] = vdotq_s32(r[4], vld1q_s8(w0 + 64), x0);  r[5] = vdotq_s32(r[5], vld1q_s8(w0 + 80), x0);
            r[6] = vdotq_s32(r[6], vld1q_s8(w0 + 96), x0);  r[7] = vdotq_s32(r[7], vld1q_s8(w0 + 112), x0);
        }
        for (int q = 0; q < 8; q++) vst1q_s32(s + 4 * q, r[q]);
    }
#else
    {
        const int8_t* w = &NET.V1W[size_t(bucket) * L1N * H];
        for (int n = 0; n < L1N; n++) {
            const int8_t* wn = w + size_t(n) * H;
            i32 t = 0;
#if defined(__AVX2__)
            const __m256i ones = _mm256_set1_epi16(1);
            __m256i c = _mm256_setzero_si256();
            int k = 0;
            for (; k + 32 <= H; k += 32)
                c = _mm256_add_epi32(c, _mm256_madd_epi16(_mm256_maddubs_epi16(_mm256_load_si256((const __m256i*)(x + k)),
                                                                                 _mm256_loadu_si256((const __m256i*)(wn + k))), ones));
            __m128i r = _mm_add_epi32(_mm256_castsi256_si128(c), _mm256_extracti128_si256(c, 1));
            r = _mm_add_epi32(r, _mm_shuffle_epi32(r, 0x4e)); r = _mm_add_epi32(r, _mm_shuffle_epi32(r, 0xb1));
            t = _mm_cvtsi128_si32(r);
            for (; k < H; k++) t += i32(x[k]) * wn[k];
#else
            for (int k = 0; k < H; k++) t += i32(x[k]) * wn[k];
#endif
            s[n] = t;
        }
    }
#endif
    alignas(16) float h[2 * L1N], h3[L2N];
    for (int n = 0; n < L1N; n++) {
        float t = float(s[n]) * NET.V1K[bucket * L1N + n];   // |s| <= 127·127·1024 < 2^24: exacta; escala por neurónio (13/11)
        t = t + NET.V1B[bucket * L1N + n];
        t = std::min(std::max(t, 0.0f), 1.0f);
        h[n] = t;
        h[L1N + n] = t * t;
    }
    const float* w2 = &NET.V2T[size_t(bucket) * 2 * L1N * L2N];   // [n][m]
    const float* b2 = &NET.V2B[size_t(bucket) * L2N];
#if defined(__ARM_NEON)
    float32x4_t t2[L2N / 4];
    for (int q = 0; q < L2N / 4; q++) t2[q] = vld1q_f32(b2 + 4 * q);
    for (int n = 0; n < 2 * L1N; n++) {
        const float32x4_t hn = vdupq_n_f32(h[n]);
        for (int q = 0; q < L2N / 4; q++) t2[q] = vaddq_f32(t2[q], vmulq_f32(vld1q_f32(w2 + n * L2N + 4 * q), hn));
    }
    const float32x4_t z = vdupq_n_f32(0.0f), one = vdupq_n_f32(1.0f);
    for (int q = 0; q < L2N / 4; q++) vst1q_f32(h3 + 4 * q, vminq_f32(vmaxq_f32(t2[q], z), one));
#elif defined(__AVX2__)
    __m256 t2[L2N / 8];
    for (int q = 0; q < L2N / 8; q++) t2[q] = _mm256_loadu_ps(b2 + 8 * q);
    for (int n = 0; n < 2 * L1N; n++) {
        const __m256 hn = _mm256_set1_ps(h[n]);
        for (int q = 0; q < L2N / 8; q++) t2[q] = _mm256_add_ps(t2[q], _mm256_mul_ps(_mm256_loadu_ps(w2 + n * L2N + 8 * q), hn));
    }
    const __m256 z = _mm256_setzero_ps(), one = _mm256_set1_ps(1.0f);
    for (int q = 0; q < L2N / 8; q++) _mm256_storeu_ps(h3 + 8 * q, _mm256_min_ps(_mm256_max_ps(t2[q], z), one));
#else
    for (int m = 0; m < L2N; m++) {
        float t = b2[m];
        for (int n = 0; n < 2 * L1N; n++) t = t + w2[n * L2N + m] * h[n];
        h3[m] = std::min(std::max(t, 0.0f), 1.0f);
    }
#endif
    float out = NET.V3B[bucket];
    for (int m = 0; m < L2N; m++) out = out + NET.V3W[bucket * L2N + m] * (h3[m] + h[m]);
    return double(out * float(NET.scale));
}

double NNUE::mlp_head(const Accumulator& a, Color us, int bucket) {
    const int H = NET.H;
    alignas(64) int8_t q[2 * NNUE_MAX_H + 64];
    for (int side = 0; side < 2; side++) {
        const i16* v = a.v[side ? ~us : us];
        int8_t* o = q + side * H;
        int h = 0;
#if defined(__ARM_NEON)
        for (; h + 16 <= H; h += 16) {
            int16x8_t x0 = vminq_s16(vmaxq_s16(vld1q_s16(v + h), vdupq_n_s16(0)), vdupq_n_s16(127));
            int16x8_t x1 = vminq_s16(vmaxq_s16(vld1q_s16(v + h + 8), vdupq_n_s16(0)), vdupq_n_s16(127));
            int16x8_t s0 = vmulq_s16(x0, x0), s1 = vmulq_s16(x1, x1);
            s0 = vshrq_n_s16(vaddq_s16(vaddq_s16(s0, vdupq_n_s16(1)), vshrq_n_s16(s0, 7)), 7);
            s1 = vshrq_n_s16(vaddq_s16(vaddq_s16(s1, vdupq_n_s16(1)), vshrq_n_s16(s1, 7)), 7);
            vst1q_s8(o + h, vcombine_s8(vmovn_s16(s0), vmovn_s16(s1)));
        }
#elif defined(__AVX2__)
        for (; h + 32 <= H; h += 32) {
            __m256i x0 = _mm256_min_epi16(_mm256_max_epi16(_mm256_loadu_si256((const __m256i*)(v + h)), _mm256_setzero_si256()), _mm256_set1_epi16(127));
            __m256i x1 = _mm256_min_epi16(_mm256_max_epi16(_mm256_loadu_si256((const __m256i*)(v + h + 16)), _mm256_setzero_si256()), _mm256_set1_epi16(127));
            __m256i s0 = _mm256_mullo_epi16(x0, x0), s1 = _mm256_mullo_epi16(x1, x1);
            s0 = _mm256_srli_epi16(_mm256_add_epi16(_mm256_add_epi16(s0, _mm256_set1_epi16(1)), _mm256_srli_epi16(s0, 7)), 7);
            s1 = _mm256_srli_epi16(_mm256_add_epi16(_mm256_add_epi16(s1, _mm256_set1_epi16(1)), _mm256_srli_epi16(s1, 7)), 7);
            __m256i p = _mm256_permute4x64_epi64(_mm256_packus_epi16(s0, s1), 0xd8);
            _mm256_storeu_si256((__m256i*)(o + h), p);
        }
#endif
        for (; h < H; h++) {
            const int x = std::clamp(int(v[h]), 0, 127);
            o[h] = int8_t((x * x + 1 + ((x * x) >> 7)) >> 7);
        }
    }
    for (int i = 2 * H; i < NET.mlp_stride; i++) q[i] = 0;
    alignas(16) float h1[64], h2[64];
    const int l1 = NET.mlp1, l2 = NET.mlp2;
    if (l1 == 16 && l2 == 32) {   // caminho fixo 16 -> 32 (o compilador desenrola e vectoriza)
        const float* b1 = &NET.MB1[size_t(bucket) * 16];
        // esparso: só os blocos de 4 entradas com algum valor não nulo (~50%; 84% das entradas são zero)
        const int nblk = (2 * H) / 4;
        const int8_t* wb = &NET.M1b[size_t(bucket) * nblk * 64];
        u32 q32[2 * NNUE_MAX_H / 4];
        std::memcpy(q32, q, size_t(nblk) * 4);
        alignas(16) int32_t s1[16];
#ifdef DIAG_SEM_HEAD
        return 0.0;
#endif
#if defined(__ARM_FEATURE_DOTPROD) && !defined(MLP_ESPARSO)
        // denso por blocos: sem lista nem saltos; o M2 faz vários vdot por ciclo, 4 cadeias x 2
        {
            int32x4_t a0 = vdupq_n_s32(0), a1 = a0, a2 = a0, a3 = a0, c0 = a0, c1 = a0, c2 = a0, c3 = a0;
            for (int blk = 0; blk < nblk; blk += 2) {
                const int8x16_t x0 = vreinterpretq_s8_u32(vdupq_n_u32(q32[blk])), x1 = vreinterpretq_s8_u32(vdupq_n_u32(q32[blk + 1]));
                const int8_t* w0 = wb + size_t(blk) * 64;
                a0 = vdotq_s32(a0, vld1q_s8(w0), x0); a1 = vdotq_s32(a1, vld1q_s8(w0 + 16), x0);
                a2 = vdotq_s32(a2, vld1q_s8(w0 + 32), x0); a3 = vdotq_s32(a3, vld1q_s8(w0 + 48), x0);
                c0 = vdotq_s32(c0, vld1q_s8(w0 + 64), x1); c1 = vdotq_s32(c1, vld1q_s8(w0 + 80), x1);
                c2 = vdotq_s32(c2, vld1q_s8(w0 + 96), x1); c3 = vdotq_s32(c3, vld1q_s8(w0 + 112), x1);
            }
            vst1q_s32(s1, vaddq_s32(a0, c0)); vst1q_s32(s1 + 4, vaddq_s32(a1, c1));
            vst1q_s32(s1 + 8, vaddq_s32(a2, c2)); vst1q_s32(s1 + 12, vaddq_s32(a3, c3));
        }
#else
        u16 nz[2 * NNUE_MAX_H / 4];
        int nnz = 0;
        for (int blk = 0; blk < nblk; blk++) { nz[nnz] = u16(blk); nnz += q32[blk] != 0; }   // sem saltos
#endif
#if defined(__ARM_FEATURE_DOTPROD) && !defined(MLP_ESPARSO)
#elif defined(__ARM_FEATURE_DOTPROD)
        // dois blocos por volta em acumuladores separados: quebra as cadeias de dependência do vdot
        int32x4_t a0 = vdupq_n_s32(0), a1 = a0, a2 = a0, a3 = a0, c0 = a0, c1 = a0, c2 = a0, c3 = a0;
        int t = 0;
        for (; t + 2 <= nnz; t += 2) {
            const int b0 = nz[t], b1i = nz[t + 1];
            const int8x16_t x0 = vreinterpretq_s8_u32(vdupq_n_u32(q32[b0])), x1 = vreinterpretq_s8_u32(vdupq_n_u32(q32[b1i]));
            const int8_t* w0 = wb + size_t(b0) * 64; const int8_t* w1p = wb + size_t(b1i) * 64;
            a0 = vdotq_s32(a0, vld1q_s8(w0), x0); a1 = vdotq_s32(a1, vld1q_s8(w0 + 16), x0);
            a2 = vdotq_s32(a2, vld1q_s8(w0 + 32), x0); a3 = vdotq_s32(a3, vld1q_s8(w0 + 48), x0);
            c0 = vdotq_s32(c0, vld1q_s8(w1p), x1); c1 = vdotq_s32(c1, vld1q_s8(w1p + 16), x1);
            c2 = vdotq_s32(c2, vld1q_s8(w1p + 32), x1); c3 = vdotq_s32(c3, vld1q_s8(w1p + 48), x1);
        }
        if (t < nnz) {
            const int b0 = nz[t];
            const int8x16_t x0 = vreinterpretq_s8_u32(vdupq_n_u32(q32[b0]));
            const int8_t* w0 = wb + size_t(b0) * 64;
            a0 = vdotq_s32(a0, vld1q_s8(w0), x0); a1 = vdotq_s32(a1, vld1q_s8(w0 + 16), x0);
            a2 = vdotq_s32(a2, vld1q_s8(w0 + 32), x0); a3 = vdotq_s32(a3, vld1q_s8(w0 + 48), x0);
        }
        vst1q_s32(s1, vaddq_s32(a0, c0)); vst1q_s32(s1 + 4, vaddq_s32(a1, c1));
        vst1q_s32(s1 + 8, vaddq_s32(a2, c2)); vst1q_s32(s1 + 12, vaddq_s32(a3, c3));
#elif defined(__AVX2__)
        const __m256i ones = _mm256_set1_epi16(1);
        __m256i acc0 = _mm256_setzero_si256(), acc1 = acc0;
        for (int t = 0; t < nnz; t++) {
            const int blk = nz[t];
            const __m256i x = _mm256_set1_epi32(int(q32[blk]));
            const int8_t* w = wb + size_t(blk) * 64;
            acc0 = _mm256_add_epi32(acc0, _mm256_madd_epi16(_mm256_maddubs_epi16(x, _mm256_loadu_si256((const __m256i*)w)), ones));
            acc1 = _mm256_add_epi32(acc1, _mm256_madd_epi16(_mm256_maddubs_epi16(x, _mm256_loadu_si256((const __m256i*)(w + 32))), ones));
        }
        _mm256_store_si256((__m256i*)s1, acc0); _mm256_store_si256((__m256i*)(s1 + 8), acc1);
#else
        for (int j = 0; j < 16; j++) s1[j] = 0;
        for (int blk = 0; blk < nblk; blk++) {
            if (!q32[blk]) continue;
            const int8_t* w = wb + size_t(blk) * 64;
            for (int j = 0; j < 16; j++) for (int k = 0; k < 4; k++) s1[j] += int(q[blk * 4 + k]) * w[j * 4 + k];
        }
#endif
#ifdef DIAG_SEM_L2
        return double(s1[0] + s1[15]) * 1e-9;
#endif
        for (int j = 0; j < 16; j++)
            h1[j] = std::clamp(float(s1[j]) * (1.0f / (127.0f * 64.0f)) + b1[j], 0.0f, 1.0f);
        const float* w2t = &NET.M2t[size_t(bucket) * 16 * 32];
        const float* b2 = &NET.MB2[size_t(bucket) * 32];
        const float* w3 = &NET.M3[size_t(bucket) * 32];
#if defined(__ARM_NEON)
        float32x4_t s[8];
        for (int v = 0; v < 8; v++) s[v] = vld1q_f32(b2 + 4 * v);
        for (int j = 0; j < 16; j++) {
            const float32x4_t hj = vdupq_n_f32(h1[j]);
            const float* row = w2t + j * 32;
            for (int v = 0; v < 8; v++) s[v] = vfmaq_f32(s[v], vld1q_f32(row + 4 * v), hj);
        }
        const float32x4_t zero = vdupq_n_f32(0.0f), one = vdupq_n_f32(1.0f);
        float32x4_t o = vdupq_n_f32(0.0f);
        for (int v = 0; v < 8; v++) o = vfmaq_f32(o, vminq_f32(vmaxq_f32(s[v], zero), one), vld1q_f32(w3 + 4 * v));
        return double(NET.MB3[bucket] + vaddvq_f32(o)) * NET.scale;
#else
        alignas(16) float s2[32];
        for (int k = 0; k < 32; k++) s2[k] = b2[k];
        for (int j = 0; j < 16; j++) {
            const float hj = h1[j];
            const float* row = w2t + j * 32;
            for (int k = 0; k < 32; k++) s2[k] += row[k] * hj;
        }
        float o[4] = {0, 0, 0, 0};
        for (int k = 0; k < 32; k += 4)
            for (int l = 0; l < 4; l++) o[l] += w3[k + l] * std::clamp(s2[k + l], 0.0f, 1.0f);
        return double(NET.MB3[bucket] + ((o[0] + o[1]) + (o[2] + o[3]))) * NET.scale;
#endif
    }
    const int8_t* w1 = &NET.M1[size_t(bucket) * l1 * NET.mlp_stride];
    for (int j = 0; j < l1; j++) {
        const float x = float(dot_q8(q, w1 + size_t(j) * NET.mlp_stride, NET.mlp_stride)) * (1.0f / (127.0f * 64.0f)) + NET.MB1[size_t(bucket) * l1 + j];
        h1[j] = std::clamp(x, 0.0f, 1.0f);
    }
    const float* w2 = &NET.M2[size_t(bucket) * l2 * l1];
    for (int k = 0; k < l2; k++) {
        float s = NET.MB2[size_t(bucket) * l2 + k];
        for (int j = 0; j < l1; j++) s += w2[size_t(k) * l1 + j] * h1[j];
        h2[k] = std::clamp(s, 0.0f, 1.0f);
    }
    float out = NET.MB3[bucket];
    for (int k = 0; k < l2; k++) out += NET.M3[size_t(bucket) * l2 + k] * h2[k];
    return double(out) * NET.scale;
}

double NNUE::correction(const Position& pos, const Accumulator& a, int bucket) {
    update_pawns(pos);
    const int H = NET.H, P = NET.pair_h, M = NET.mix_h, width = 2 * H + 2 * P;
    const Color us = pos.side_to_move();
    i16 input[2 * NNUE_MAX_H + 2 * NNUE_MAX_PAIR_H];
    for (int side = 0; side < 2; side++) {
        const Color c = side ? ~us : us;
        int h = 0;
#if defined(__ARM_NEON)
        for (; h + 8 <= H; h += 8) {
            int16x8_t x = vminq_s16(vmaxq_s16(vld1q_s16(a.v[c] + h), vdupq_n_s16(0)), vdupq_n_s16(127));
            int16x8_t sq = vmulq_s16(x, x);
            // floor(n/127) = (n+1+(n>>7))>>7 para 0 <= n <= 16129.
            int16x8_t q = vshrq_n_s16(vaddq_s16(vaddq_s16(sq, vdupq_n_s16(1)), vshrq_n_s16(sq, 7)), 7);
            vst1q_s16(input + side * H + h, q);
        }
#elif defined(__AVX2__)
        for (; h + 16 <= H; h += 16) {
            __m256i x = _mm256_min_epi16(_mm256_max_epi16(_mm256_loadu_si256((const __m256i*)(a.v[c] + h)), _mm256_setzero_si256()), _mm256_set1_epi16(127));
            __m256i sq = _mm256_mullo_epi16(x, x);
            __m256i q = _mm256_srli_epi16(_mm256_add_epi16(_mm256_add_epi16(sq, _mm256_set1_epi16(1)), _mm256_srli_epi16(sq, 7)), 7);
            _mm256_storeu_si256((__m256i*)(input + side * H + h), q);
        }
#endif
        for (; h < H; h++) {
            const int x = std::clamp(int(a.v[c][h]), 0, 127);
            input[side * H + h] = i16(x * x / 127);
        }
        for (int h = 0; h < P; h++) input[2 * H + side * P + h] = i16(std::clamp(pawns.v[c][h], 0, 127));
    }
    i64 out = NET.RB[bucket];
#if defined(__ARM_FEATURE_DOTPROD)
    alignas(16) int8_t compact[2 * NNUE_MAX_H + 2 * NNUE_MAX_PAIR_H + 16] = {};
    int i = 0;
    for (; i + 8 <= width; i += 8) vst1_s8(compact + i, vmovn_s16(vld1q_s16(input + i)));
    for (; i < width; i++) compact[i] = int8_t(input[i]);
#endif
    for (int h = 0; h < M; h++) {
        const int output_weight = NET.RW[size_t(bucket) * M + h];
        if (!output_weight) continue;
        i64 sum = NET.MB[h];
#if defined(__ARM_FEATURE_DOTPROD)
        sum += mix_dot8(compact, &NET.MW8[size_t(h) * NET.mix_stride], NET.mix_stride);
        for (const auto& extra : NET.MW_extra[h]) sum += i64(input[extra.first]) * extra.second;
#else
        sum += mix_dot(input, &NET.MW[size_t(h) * width], width);
#endif
        const i64 x = std::clamp<i64>(sum / 64, 0, 127);
        out += x * output_weight;
    }
    return double(out) / (127.0 * 64.0) * NET.scale;
}

// Refresh de UM lado a partir da tabela Finny da zona actual do rei desse lado: só as peças que
// mudaram desde a última vez que esta entrada foi usada. Entrada nova = viés + tabuleiro inteiro,
// ou seja exactamente o refresh antigo. A soma é inteira (módulo 2^16), por isso a ordem não importa.
void NNUE::refresh_side(const Position& pos, int idx, Color c) {
    const int H = NET.H;
    const int kz = king_key(c, pos.king_sq(c));
    FinnyEntry& e = finny[c][kz];
    const bool cold = !e.valid;
    // Recolher primeiro as colunas; cada perspectiva só tem até 64 casas ocupadas.
    // Aritmética modular int16 como antes, nunca saturar deltas intermédios.
    const i16* sub[64]; const i16* add[64];
    int ns = 0, na = 0;
    for (int p = 0; p < 12; p++) {
        const Piece pc = Piece(p);
        const u64 now = pos.pieces(color_of(pc), type_of(pc));
        const u64 old = cold ? 0 : e.bb[p];
        u64 rem = old & ~now, ins = now & ~old;
        while (rem) sub[ns++] = &NET.W[size_t(feature(c, pc, pop_lsb(rem), kz)) * H];
        while (ins) add[na++] = &NET.W[size_t(feature(c, pc, pop_lsb(ins), kz)) * H];
        e.bb[p] = now;
    }
    const i16* in = cold ? NET.B.data() : e.v;
    i16* out = acc[idx].v[c];
    int i = 0;
#if defined(__ARM_NEON)
    for (; i + 32 <= H; i += 32) {
        int16x8_t a = vld1q_s16(in + i), b = vld1q_s16(in + i + 8);
        int16x8_t d = vld1q_s16(in + i + 16), f = vld1q_s16(in + i + 24);
        for (int k = 0; k < ns; k++) {
            a = vsubq_s16(a, vld1q_s16(sub[k] + i)); b = vsubq_s16(b, vld1q_s16(sub[k] + i + 8));
            d = vsubq_s16(d, vld1q_s16(sub[k] + i + 16)); f = vsubq_s16(f, vld1q_s16(sub[k] + i + 24));
        }
        for (int k = 0; k < na; k++) {
            a = vaddq_s16(a, vld1q_s16(add[k] + i)); b = vaddq_s16(b, vld1q_s16(add[k] + i + 8));
            d = vaddq_s16(d, vld1q_s16(add[k] + i + 16)); f = vaddq_s16(f, vld1q_s16(add[k] + i + 24));
        }
        vst1q_s16(e.v + i, a); vst1q_s16(e.v + i + 8, b);
        vst1q_s16(e.v + i + 16, d); vst1q_s16(e.v + i + 24, f);
        vst1q_s16(out + i, a); vst1q_s16(out + i + 8, b);
        vst1q_s16(out + i + 16, d); vst1q_s16(out + i + 24, f);
    }
    for (; i + 8 <= H; i += 8) {
        int16x8_t a = vld1q_s16(in + i);
        for (int k = 0; k < ns; k++) a = vsubq_s16(a, vld1q_s16(sub[k] + i));
        for (int k = 0; k < na; k++) a = vaddq_s16(a, vld1q_s16(add[k] + i));
        vst1q_s16(e.v + i, a); vst1q_s16(out + i, a);
    }
#elif defined(__AVX2__)
    for (; i + 32 <= H; i += 32) {
        __m256i a = _mm256_loadu_si256((const __m256i*)(in + i));
        __m256i b = _mm256_loadu_si256((const __m256i*)(in + i + 16));
        for (int k = 0; k < ns; k++) {
            a = _mm256_sub_epi16(a, _mm256_loadu_si256((const __m256i*)(sub[k] + i)));
            b = _mm256_sub_epi16(b, _mm256_loadu_si256((const __m256i*)(sub[k] + i + 16)));
        }
        for (int k = 0; k < na; k++) {
            a = _mm256_add_epi16(a, _mm256_loadu_si256((const __m256i*)(add[k] + i)));
            b = _mm256_add_epi16(b, _mm256_loadu_si256((const __m256i*)(add[k] + i + 16)));
        }
        _mm256_storeu_si256((__m256i*)(e.v + i), a); _mm256_storeu_si256((__m256i*)(e.v + i + 16), b);
        _mm256_storeu_si256((__m256i*)(out + i), a); _mm256_storeu_si256((__m256i*)(out + i + 16), b);
    }
    for (; i + 16 <= H; i += 16) {
        __m256i a = _mm256_loadu_si256((const __m256i*)(in + i));
        for (int k = 0; k < ns; k++) a = _mm256_sub_epi16(a, _mm256_loadu_si256((const __m256i*)(sub[k] + i)));
        for (int k = 0; k < na; k++) a = _mm256_add_epi16(a, _mm256_loadu_si256((const __m256i*)(add[k] + i)));
        _mm256_storeu_si256((__m256i*)(e.v + i), a); _mm256_storeu_si256((__m256i*)(out + i), a);
    }
#endif
    for (; i < H; i++) {
        unsigned a = u16(in[i]);
        for (int k = 0; k < ns; k++) a -= unsigned(u16(sub[k][i]));
        for (int k = 0; k < na; k++) a += unsigned(u16(add[k][i]));
        out[i] = e.v[i] = i16(u16(a));
    }
    e.valid = true;
    acc[idx].kz[c] = kz;
}

// Máscara das cores cuja chave do rei (balde ou espelho) mudou ao longo de j+1..idx (kz[2] fica com a final).
// Lê só do DirtyPiece de cada lance — nunca da posição actual, que só reflecte o último ply (idx).
static int zone_changes(const Position& pos, int j, int idx, int kz[2], int interested = 3) {
    int mask = 0;
    for (int k = j + 1; k <= idx; k++) {
        const DirtyPiece& d = pos.state_index(k).dirty;
        for (int m = 0; m < d.n; m++) {
            if (type_of(d.pc[m]) != KING) continue;
            Color c = color_of(d.pc[m]);
            if (!(interested & (1 << c))) continue;
            int nkz = king_key(c, d.to[m]);
            if (nkz != kz[c]) { kz[c] = nkz; mask |= 1 << c; }
        }
    }
    return mask;
}

// Actualização fundida (1 passagem: o = a - s + p [- s2]) em vez de memcpy + uma passagem de leitura/escrita por coluna.
// Soma módulo 2^16, a ordem não importa: o resultado é bit a bit o mesmo.
static inline void upd_s_a(i16* __restrict o, const i16* __restrict a, const i16* __restrict s, const i16* __restrict p, int H) {
    for (int i = 0; i < H; i++) o[i] = i16(a[i] - s[i] + p[i]);
}
static inline void upd_ss_a(i16* __restrict o, const i16* __restrict a, const i16* __restrict s, const i16* __restrict s2, const i16* __restrict p, int H) {
    for (int i = 0; i < H; i++) o[i] = i16(a[i] - s[i] - s2[i] + p[i]);
}

void NNUE::apply_side(const DirtyPiece& d, const Accumulator& from, Accumulator& to, Color c) {
    const int H = NET.H;
    const int kz = from.kz[c];
    to.kz[c] = kz;
    const i16* sub[3]; const i16* add[3]; int ns = 0, na = 0;
    for (int k = 0; k < d.n; k++) {
        if (d.from[k] < 64) sub[ns++] = &NET.W[size_t(feature(c, d.pc[k], d.from[k], kz)) * H];
        if (d.to[k] < 64) add[na++] = &NET.W[size_t(feature(c, d.pc[k], d.to[k], kz)) * H];
    }
    i16* out = to.v[c]; const i16* in = from.v[c];
    int si = 0, ai = 0;
    if (ns >= 2 && na >= 1) { upd_ss_a(out, in, sub[0], sub[1], add[0], H); si = 2; ai = 1; }
    else if (ns >= 1 && na >= 1) { upd_s_a(out, in, sub[0], add[0], H); si = 1; ai = 1; }
    else std::memcpy(out, in, size_t(H) * 2);
    for (; si < ns; si++) sub_col(out, sub[si], H);
    for (; ai < na; ai++) add_col(out, add[ai], H);
}

// Soma exacta da camada de saída: Σ act(v + d) * w, com act = clamp(·,0,127) ou o seu quadrado.
// d = linha da tabela de ameaças (só com D=true); a soma v + d é modular de 16 bits, como no acumulador.
#if defined(__ARM_NEON)
template <bool D> static inline int16x8_t ld8(const i16* v, const i16* d, int i) {
    int16x8_t x = vld1q_s16(v + i);
    if constexpr (D) x = vaddq_s16(x, vld1q_s16(d + i));
    return x;
}
#elif defined(__AVX2__)
template <bool D> static inline __m256i ld16(const i16* v, const i16* d, int i) {
    __m256i x = _mm256_loadu_si256((const __m256i*)(v + i));
    if constexpr (D) x = _mm256_add_epi16(x, _mm256_loadu_si256((const __m256i*)(d + i)));
    return x;
}
#endif

template <bool D>
static inline i64 output_half(const i16* v, const i16* d, const i16* w, int H, bool screlu) {
#if defined(__ARM_NEON)
    int64x2_t acc64 = vdupq_n_s64(0);
    const int16x8_t zero = vdupq_n_s16(0), top = vdupq_n_s16(127);
    if (screlu && NET.w2_small) {
        // Quatro acumuladores independentes (16 entradas por volta): as multiplicações-acumulações deixam de
        // esperar umas pelas outras. Soma inteira, a ordem não importa: o resultado é o mesmo bit a bit.
        int32x4_t a0 = vdupq_n_s32(0), a1 = a0, a2 = a0, a3 = a0;
        for (int i = 0; i < H; i += 16) {
            int16x8_t x0 = vminq_s16(vmaxq_s16(ld8<D>(v, d, i), zero), top);
            int16x8_t x1 = vminq_s16(vmaxq_s16(ld8<D>(v, d, i + 8), zero), top);
            int16x8_t xw0 = vmulq_s16(x0, vld1q_s16(w + i));
            int16x8_t xw1 = vmulq_s16(x1, vld1q_s16(w + i + 8));
            a0 = vmlal_s16(a0, vget_low_s16(x0), vget_low_s16(xw0));
            a1 = vmlal_high_s16(a1, x0, xw0);
            a2 = vmlal_s16(a2, vget_low_s16(x1), vget_low_s16(xw1));
            a3 = vmlal_high_s16(a3, x1, xw1);
            if ((i & 63) == 48) {
                acc64 = vpadalq_s32(acc64, vaddq_s32(a0, a1)); acc64 = vpadalq_s32(acc64, vaddq_s32(a2, a3));
                a0 = a1 = a2 = a3 = vdupq_n_s32(0);
            }
        }
        acc64 = vpadalq_s32(acc64, vaddq_s32(a0, a1)); acc64 = vpadalq_s32(acc64, vaddq_s32(a2, a3));
    } else if (screlu) {
        // x <= 127 => x² <= 16129 cabe em 16 bits; |x²·w| <= 5,3e8 cabe em 32; o par soma em 64. Exacto.
        for (int i = 0; i < H; i += 8) {
            int16x8_t x = vminq_s16(vmaxq_s16(ld8<D>(v, d, i), zero), top);
            int16x8_t sq = vmulq_s16(x, x);
            int16x8_t ww = vld1q_s16(w + i);
            acc64 = vpadalq_s32(acc64, vmull_s16(vget_low_s16(sq), vget_low_s16(ww)));
            acc64 = vpadalq_s32(acc64, vmull_high_s16(sq, ww));
        }
    } else {
        int32x4_t acc32 = vdupq_n_s32(0);
        for (int i = 0; i < H; i += 8) {
            int16x8_t x = vminq_s16(vmaxq_s16(ld8<D>(v, d, i), zero), top);
            int16x8_t ww = vld1q_s16(w + i);
            acc32 = vmlal_s16(acc32, vget_low_s16(x), vget_low_s16(ww));
            acc32 = vmlal_high_s16(acc32, x, ww);
            if ((i & 63) == 56) { acc64 = vpadalq_s32(acc64, acc32); acc32 = vdupq_n_s32(0); }
        }
        acc64 = vpadalq_s32(acc64, acc32);
    }
    return vgetq_lane_s64(acc64, 0) + vgetq_lane_s64(acc64, 1);
#elif defined(__AVX2__)
    // madd: soma de pares em 32 bits (CReLU: |x*w| <= 4,2e6; SCReLU: |x2*w| <= 5,3e8, par <= 1,06e9),
    // depois alarga para 64 bits a cada passo — exacto como o escalar.
    const __m256i zero = _mm256_setzero_si256(), top = _mm256_set1_epi16(127);
    if (screlu && NET.w2_small) {
        // Como no NEON: |x·w| <= 127·258 cabe em 16 bits, x²·w = madd(x, x·w). Par <= 2·127·32766 = 8,3e6; com H <= 1024
        // cada faixa soma no máximo 64 pares (<= 5,3e8 < 2^31): acumula-se em 32 bits e alarga-se uma vez no fim. Exacto.
        __m256i a0 = _mm256_setzero_si256(), a1 = a0;
        int i = 0;
        for (; i + 32 <= H; i += 32) {
            __m256i x0 = _mm256_min_epi16(_mm256_max_epi16(ld16<D>(v, d, i), zero), top);
            __m256i x1 = _mm256_min_epi16(_mm256_max_epi16(ld16<D>(v, d, i + 16), zero), top);
            a0 = _mm256_add_epi32(a0, _mm256_madd_epi16(x0, _mm256_mullo_epi16(x0, _mm256_loadu_si256((const __m256i*)(w + i)))));
            a1 = _mm256_add_epi32(a1, _mm256_madd_epi16(x1, _mm256_mullo_epi16(x1, _mm256_loadu_si256((const __m256i*)(w + i + 16)))));
        }
        for (; i < H; i += 16) {
            __m256i x0 = _mm256_min_epi16(_mm256_max_epi16(ld16<D>(v, d, i), zero), top);
            a0 = _mm256_add_epi32(a0, _mm256_madd_epi16(x0, _mm256_mullo_epi16(x0, _mm256_loadu_si256((const __m256i*)(w + i)))));
        }
        __m256i t64 = _mm256_add_epi64(_mm256_cvtepi32_epi64(_mm256_castsi256_si128(a0)), _mm256_cvtepi32_epi64(_mm256_extracti128_si256(a0, 1)));
        t64 = _mm256_add_epi64(t64, _mm256_add_epi64(_mm256_cvtepi32_epi64(_mm256_castsi256_si128(a1)), _mm256_cvtepi32_epi64(_mm256_extracti128_si256(a1, 1))));
        alignas(32) i64 q[4];
        _mm256_store_si256((__m256i*)q, t64);
        return q[0] + q[1] + q[2] + q[3];
    }
    __m256i acc64 = _mm256_setzero_si256();
    for (int i = 0; i < H; i += 16) {
        __m256i x = _mm256_min_epi16(_mm256_max_epi16(ld16<D>(v, d, i), zero), top);
        if (screlu) x = _mm256_mullo_epi16(x, x);
        __m256i p = _mm256_madd_epi16(x, _mm256_loadu_si256((const __m256i*)(w + i)));
        acc64 = _mm256_add_epi64(acc64, _mm256_cvtepi32_epi64(_mm256_castsi256_si128(p)));
        acc64 = _mm256_add_epi64(acc64, _mm256_cvtepi32_epi64(_mm256_extracti128_si256(p, 1)));
    }
    alignas(32) i64 t[4];
    _mm256_store_si256((__m256i*)t, acc64);
    return t[0] + t[1] + t[2] + t[3];
#else
    i64 s = 0;
    for (int i = 0; i < H; i++) {
        const int r = D ? i16(v[i] + d[i]) : v[i];
        int x = r < 0 ? 0 : (r > 127 ? 127 : r);
        if (screlu) x *= x;
        s += i64(x) * w[i];
    }
    return s;
#endif
}

#ifdef V16_CONTAR
#include <cstdio>
#include <cstdlib>
static long long C_ev=0, C_full=0, C_inc=0, C_cols=0, C_cur=0, C_dist=0, C_noanc=0;
// 08/11: reutilização de deltas de ameaças (ideia 3 do Álvaro): quantas aplicações repetem a mesma lista (+/−) já vista,
// numa tabela de 64 ou 1024 entradas por chave de 64 bits; ponderado pelas colunas que se poupariam.
static unsigned long long CR_k64[64], CR_k1k[1024]; static long long CR_n=0, CR_cols=0, CR_h64=0, CR_h1k=0, CR_c64=0, CR_c1k=0;
static inline void conta_reuso(const u16* f, int na, int ns) {
    unsigned long long h = 0x9E3779B97F4A7C15ull ^ (unsigned long long)(na * 131 + ns);
    for (int i = 0; i < na + ns; i++) h = (h ^ f[i]) * 0x100000001B3ull;
    h ^= h >> 29; if (!h) h = 1;
    const int cols = na + ns; CR_n++; CR_cols += cols;
    unsigned long long& a = CR_k64[h & 63]; if (a == h) { CR_h64++; CR_c64 += cols; } else a = h;
    unsigned long long& b = CR_k1k[h & 1023]; if (b == h) { CR_h1k++; CR_c1k += cols; } else b = h;
}
static struct CRImp { ~CRImp(){ if(CR_n) fprintf(stderr,"REUSO deltas %lld (colunas %lld) | 64 entradas: acertos %.1f %% (colunas %.1f %%) | 1024: acertos %.1f %% (colunas %.1f %%)\n",
  CR_n, CR_cols, 100.0*CR_h64/CR_n, 100.0*CR_c64/CR_cols, 100.0*CR_h1k/CR_n, 100.0*CR_c1k/CR_cols);} } CR_imp;
static struct CImp { ~CImp(){ if(C_ev) fprintf(stderr,"CONTAR aval %lld | por perspectiva: completo %lld (sem antepassado %lld) incremental %lld | colunas/aval %.2f | ameaças/persp %.2f | distância média %.2f\n",
  C_ev, C_full, C_noanc, C_inc, double(C_cols)/C_ev, double(C_cur)/(2*C_ev), C_inc? double(C_dist)/C_inc:0.0);} } C_imp;
#define CONTA(x) (x)
#else
#define CONTA(x) ((void)0)
#endif

// V16: dst = src + Σ colunas(add) − Σ colunas(sub), em blocos de 64 canais mantidos em registos (lê src e cada coluna uma vez,
// escreve dst uma vez). Aritmética i16 modular, igual à da versão escalar.
static inline void ameacas_aplicar(const i16* src, i16* dst, int H, const u16* add, int na, const u16* sub, int ns) {
    const i16* TW = NET.TW.data();
#if defined(__ARM_NEON)
    if (!NET.TW8.empty()) {
        // pesos em 8 bits: 64 canais = 4 cargas de 16 bytes, somadas a 8 acumuladores i16 com alargamento (exacto: os mesmos valores)
        const int8_t* T8 = NET.TW8.data();
        for (int o = 0; o < H; o += 64) {
            int16x8_t r0 = vld1q_s16(src + o), r1 = vld1q_s16(src + o + 8), r2 = vld1q_s16(src + o + 16), r3 = vld1q_s16(src + o + 24),
                      r4 = vld1q_s16(src + o + 32), r5 = vld1q_s16(src + o + 40), r6 = vld1q_s16(src + o + 48), r7 = vld1q_s16(src + o + 56);
            for (int a = 0; a < na; a++) {
                const int8_t* c = T8 + size_t(add[a]) * H + o;
                const int8x16_t x0 = vld1q_s8(c), x1 = vld1q_s8(c + 16), x2 = vld1q_s8(c + 32), x3 = vld1q_s8(c + 48);
                r0 = vaddw_s8(r0, vget_low_s8(x0)); r1 = vaddw_high_s8(r1, x0); r2 = vaddw_s8(r2, vget_low_s8(x1)); r3 = vaddw_high_s8(r3, x1);
                r4 = vaddw_s8(r4, vget_low_s8(x2)); r5 = vaddw_high_s8(r5, x2); r6 = vaddw_s8(r6, vget_low_s8(x3)); r7 = vaddw_high_s8(r7, x3);
            }
            for (int a = 0; a < ns; a++) {
                const int8_t* c = T8 + size_t(sub[a]) * H + o;
                const int8x16_t x0 = vld1q_s8(c), x1 = vld1q_s8(c + 16), x2 = vld1q_s8(c + 32), x3 = vld1q_s8(c + 48);
                r0 = vsubw_s8(r0, vget_low_s8(x0)); r1 = vsubw_high_s8(r1, x0); r2 = vsubw_s8(r2, vget_low_s8(x1)); r3 = vsubw_high_s8(r3, x1);
                r4 = vsubw_s8(r4, vget_low_s8(x2)); r5 = vsubw_high_s8(r5, x2); r6 = vsubw_s8(r6, vget_low_s8(x3)); r7 = vsubw_high_s8(r7, x3);
            }
            vst1q_s16(dst + o, r0); vst1q_s16(dst + o + 8, r1); vst1q_s16(dst + o + 16, r2); vst1q_s16(dst + o + 24, r3);
            vst1q_s16(dst + o + 32, r4); vst1q_s16(dst + o + 40, r5); vst1q_s16(dst + o + 48, r6); vst1q_s16(dst + o + 56, r7);
        }
        return;
    }
    for (int o = 0; o < H; o += 64) {
        int16x8_t r0 = vld1q_s16(src + o), r1 = vld1q_s16(src + o + 8), r2 = vld1q_s16(src + o + 16), r3 = vld1q_s16(src + o + 24),
                  r4 = vld1q_s16(src + o + 32), r5 = vld1q_s16(src + o + 40), r6 = vld1q_s16(src + o + 48), r7 = vld1q_s16(src + o + 56);
        for (int a = 0; a < na; a++) {
            const i16* c = TW + size_t(add[a]) * H + o;
            r0 = vaddq_s16(r0, vld1q_s16(c)); r1 = vaddq_s16(r1, vld1q_s16(c + 8)); r2 = vaddq_s16(r2, vld1q_s16(c + 16)); r3 = vaddq_s16(r3, vld1q_s16(c + 24));
            r4 = vaddq_s16(r4, vld1q_s16(c + 32)); r5 = vaddq_s16(r5, vld1q_s16(c + 40)); r6 = vaddq_s16(r6, vld1q_s16(c + 48)); r7 = vaddq_s16(r7, vld1q_s16(c + 56));
        }
        for (int a = 0; a < ns; a++) {
            const i16* c = TW + size_t(sub[a]) * H + o;
            r0 = vsubq_s16(r0, vld1q_s16(c)); r1 = vsubq_s16(r1, vld1q_s16(c + 8)); r2 = vsubq_s16(r2, vld1q_s16(c + 16)); r3 = vsubq_s16(r3, vld1q_s16(c + 24));
            r4 = vsubq_s16(r4, vld1q_s16(c + 32)); r5 = vsubq_s16(r5, vld1q_s16(c + 40)); r6 = vsubq_s16(r6, vld1q_s16(c + 48)); r7 = vsubq_s16(r7, vld1q_s16(c + 56));
        }
        vst1q_s16(dst + o, r0); vst1q_s16(dst + o + 8, r1); vst1q_s16(dst + o + 16, r2); vst1q_s16(dst + o + 24, r3);
        vst1q_s16(dst + o + 32, r4); vst1q_s16(dst + o + 40, r5); vst1q_s16(dst + o + 48, r6); vst1q_s16(dst + o + 56, r7);
    }
#elif defined(__AVX2__)
    if (!NET.TW8.empty()) {
        const int8_t* T8 = NET.TW8.data();
        for (int o = 0; o < H; o += 64) {
            __m256i r0 = _mm256_loadu_si256((const __m256i*)(src + o)), r1 = _mm256_loadu_si256((const __m256i*)(src + o + 16)),
                    r2 = _mm256_loadu_si256((const __m256i*)(src + o + 32)), r3 = _mm256_loadu_si256((const __m256i*)(src + o + 48));
            for (int a = 0; a < na; a++) {
                const int8_t* c = T8 + size_t(add[a]) * H + o;
                r0 = _mm256_add_epi16(r0, _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i*)c)));
                r1 = _mm256_add_epi16(r1, _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i*)(c + 16))));
                r2 = _mm256_add_epi16(r2, _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i*)(c + 32))));
                r3 = _mm256_add_epi16(r3, _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i*)(c + 48))));
            }
            for (int a = 0; a < ns; a++) {
                const int8_t* c = T8 + size_t(sub[a]) * H + o;
                r0 = _mm256_sub_epi16(r0, _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i*)c)));
                r1 = _mm256_sub_epi16(r1, _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i*)(c + 16))));
                r2 = _mm256_sub_epi16(r2, _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i*)(c + 32))));
                r3 = _mm256_sub_epi16(r3, _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i*)(c + 48))));
            }
            _mm256_storeu_si256((__m256i*)(dst + o), r0); _mm256_storeu_si256((__m256i*)(dst + o + 16), r1);
            _mm256_storeu_si256((__m256i*)(dst + o + 32), r2); _mm256_storeu_si256((__m256i*)(dst + o + 48), r3);
        }
        return;
    }
    for (int o = 0; o < H; o += 64) {
        __m256i r0 = _mm256_loadu_si256((const __m256i*)(src + o)), r1 = _mm256_loadu_si256((const __m256i*)(src + o + 16)),
                r2 = _mm256_loadu_si256((const __m256i*)(src + o + 32)), r3 = _mm256_loadu_si256((const __m256i*)(src + o + 48));
        for (int a = 0; a < na; a++) {
            const i16* c = TW + size_t(add[a]) * H + o;
            r0 = _mm256_add_epi16(r0, _mm256_loadu_si256((const __m256i*)c)); r1 = _mm256_add_epi16(r1, _mm256_loadu_si256((const __m256i*)(c + 16)));
            r2 = _mm256_add_epi16(r2, _mm256_loadu_si256((const __m256i*)(c + 32))); r3 = _mm256_add_epi16(r3, _mm256_loadu_si256((const __m256i*)(c + 48)));
        }
        for (int a = 0; a < ns; a++) {
            const i16* c = TW + size_t(sub[a]) * H + o;
            r0 = _mm256_sub_epi16(r0, _mm256_loadu_si256((const __m256i*)c)); r1 = _mm256_sub_epi16(r1, _mm256_loadu_si256((const __m256i*)(c + 16)));
            r2 = _mm256_sub_epi16(r2, _mm256_loadu_si256((const __m256i*)(c + 32))); r3 = _mm256_sub_epi16(r3, _mm256_loadu_si256((const __m256i*)(c + 48)));
        }
        _mm256_storeu_si256((__m256i*)(dst + o), r0); _mm256_storeu_si256((__m256i*)(dst + o + 16), r1);
        _mm256_storeu_si256((__m256i*)(dst + o + 32), r2); _mm256_storeu_si256((__m256i*)(dst + o + 48), r3);
    }
#else
    for (int x = 0; x < H; x++) dst[x] = src[x];
    for (int a = 0; a < na; a++) { const i16* c = TW + size_t(add[a]) * H; for (int x = 0; x < H; x++) dst[x] = i16(dst[x] + c[x]); }
    for (int a = 0; a < ns; a++) { const i16* c = TW + size_t(sub[a]) * H; for (int x = 0; x < H; x++) dst[x] = i16(dst[x] - c[x]); }
#endif
}

// 09/11 (velocidade): pré-carregar colunas. As tabelas (peças ~19 MB i16, ameaças+pares ~49 MB int8) não cabem na cache: sem isto
// cada coluna é um salto à RAM à espera do anterior. Pedir todas de uma vez deixa a memória trazê-las em paralelo. Não muda contas.
static inline void pre_col(const void* p, size_t bytes) {
    const char* c = static_cast<const char*>(p);
    for (size_t o = 0; o < bytes; o += 64) __builtin_prefetch(c + o);
}

int NNUE::evaluate(const Position& pos) {
    const int idx = pos.stack_size();
    const int pending = int(!acc[idx].ok[WHITE]) | (int(!acc[idx].ok[BLACK]) << 1);
    if (pending) {
        int parent[2] = {idx, idx};
        int full = 0;
        for (int c = 0; c < 2; c++) if (pending & (1 << c)) {
            int& j = parent[c];
            while (j > 0 && !acc[j].ok[c]) j--;
            if (!acc[j].ok[c] || idx - j > 24) full |= 1 << c;
        }
        if (NET.king_zones > 1 || NET.mirror) {
            // Caminho comum: um só varrimento dos deltas para ambos os lados.
            if (pending == 3 && full == 0 && parent[WHITE] == parent[BLACK]) {
                const int j = parent[WHITE];
                int kz[2] = {acc[j].kz[WHITE], acc[j].kz[BLACK]};
                full = zone_changes(pos, j, idx, kz);
            } else for (int c = 0; c < 2; c++) if ((pending & ~full) & (1 << c)) {
                // O outro lado pode ainda não ter chave inicializada: não a ler.
                int kz[2] = {};
                kz[c] = acc[parent[c]].kz[c];
                full |= zone_changes(pos, parent[c], idx, kz, 1 << c);
            }
        }
#ifdef V17_PRE   // 09/11 19:45: no M2 deu −2,2 % / +0,2 % / −1,5 % (zero): desligado; testar em x86
        for (int c = 0; c < 2; c++) if ((pending & ~full) & (1 << c)) {
            const int kz = acc[parent[c]].kz[c];
            for (int k = parent[c] + 1; k <= idx; k++) {
                const DirtyPiece& d = pos.state_index(k).dirty;
                for (int e = 0; e < d.n; e++) {
                    if (d.from[e] < 64) pre_col(&NET.W[size_t(feature(Color(c), d.pc[e], d.from[e], kz)) * NET.H], size_t(NET.H) * 2);
                    if (d.to[e] < 64) pre_col(&NET.W[size_t(feature(Color(c), d.pc[e], d.to[e], kz)) * NET.H], size_t(NET.H) * 2);
                }
            }
        }
#endif
        for (int c = 0; c < 2; c++) if (pending & (1 << c)) {
            if (full >> c & 1) refresh_side(pos, idx, Color(c));
            else for (int k = parent[c] + 1; k <= idx; k++) {
                apply_side(pos.state_index(k).dirty, acc[k - 1], acc[k], Color(c));
                acc[k].ok[c] = true;
            }
            acc[idx].ok[c] = true;
        }
    }
    const Accumulator& a = acc[idx];
    const Color us = pos.side_to_move();
    if (NET.v15) {
        const int b = std::clamp((popcount(pos.pieces()) - 2) / 4, 0, NET.buckets - 1);
        if (NET.threats_n) {
            // V16 piloto: recálculo completo das ameaças em cada avaliação (lento, exacto); soma em 32 bits saturada a 16
            // (a cabeça corta em [0,255], por isso a saturação não muda o resultado).
            static thread_local std::vector<int> ts, tn;
            static thread_local Accumulator t;
            const int H = NET.H;
            if (NET.threats_i16 && !forcar_completo) {
                // Incremental por lance (07/11): parte do antepassado válido mais próximo e aplica, nível a nível, as variações
                // que make_move guardou (pos.threat_delta). Sem antepassado, rei a mudar de metade ou cadeia > 32: refazer.
                ThreatAcc& T = tacc[idx];
                int jj[2] = {idx, idx};
                bool refazer[2] = {false, false};
                int lo = idx;
                for (int c = 0; c < 2; c++) {
                    if (T.ok[c]) continue;
                    int j = idx;
                    while (!tacc[j].ok[c]) {
                        if (j == 0 || idx - j >= 32 || ameacas_rei_muda(pos.state_index(j).dirty, c)) { refazer[c] = true; break; }
                        j--;
                    }
                    jj[c] = j;
                    if (!refazer[c]) lo = std::min(lo, j);
                }
                // variações preguiçosas: calcular as que faltam em (lo, idx], reconstruindo os pais a partir do tabuleiro actual
                bool falta = false;
                for (int k = lo + 1; k <= idx; k++) falta |= !pos.threat_delta(k).pronto;
                if (falta) {
                    static thread_local Tab tabs[2];
                    Tab* cur = &tabs[0]; Tab* par = &tabs[1];
                    tab_de(pos, *cur);
                    for (int k = idx; k > lo; k--) {
                        const DirtyPiece& dp = pos.state_index(k).dirty;
                        *par = *cur; tab_desfaz(*par, dp);
                        AmeacaDelta& d = pos.threat_delta(k);
                        if (!d.pronto) ameacas_delta_tab(*par, *cur, dp, d);
                        std::swap(cur, par);
                    }
                }
                for (int c = 0; c < 2; c++)
                    if (!T.ok[c] && !refazer[c])
                        for (int k = jj[c] + 1; k <= idx; k++) if (pos.threat_delta(k).full[c]) { refazer[c] = true; break; }
#ifdef V17_PRE   // 09/11 19:45: no M2 deu −2,2 % / +0,2 % / −1,5 % (zero): desligado; testar em x86
                {
                    const bool b8 = !NET.TW8.empty();
                    const char* base = b8 ? reinterpret_cast<const char*>(NET.TW8.data()) : reinterpret_cast<const char*>(NET.TW.data());
                    const size_t lin = size_t(H) * (b8 ? 1 : 2);
                    for (int c = 0; c < 2; c++) {
                        if (T.ok[c] || refazer[c]) continue;
                        for (int k = jj[c] + 1; k <= idx; k++) {
                            const AmeacaDelta& d = pos.threat_delta(k);
                            const u16* f = d.f + (c == 1 ? d.na[0] + d.ns[0] : 0);
                            for (int e = 0; e < d.na[c] + d.ns[c]; e++) pre_col(base + size_t(f[e]) * lin, lin);
                        }
                    }
                }
#endif
                for (int c = 0; c < 2; c++) {
                    if (T.ok[c]) continue;
                    const int j = jj[c];
                    CONTA(refazer[c] ? (C_full++, C_noanc += (j == 0 || idx - j >= 32)) : (C_inc++, C_dist += idx - j));
                    if (refazer[c]) {
                        ameacas_persp(pos, Color(c), ts);
                        static thread_local u16 lista[1024];
                        static const i16 zeros[NNUE_MAX_H] = {};
                        int nl = 0;
                        for (int f : ts) if (nl < 1024) lista[nl++] = u16(f);
                        if (nl == int(ts.size())) ameacas_aplicar(zeros, T.v[c], H, lista, nl, nullptr, 0);
                        else {
                            i16* dst = T.v[c];
                            for (int k = 0; k < H; k++) dst[k] = 0;
                            for (int f : ts) { const i16* col = &NET.TW[size_t(f) * H]; for (int k = 0; k < H; k++) dst[k] = i16(dst[k] + col[k]); }
                        }
                        CONTA(C_cols += ts.size());
                        T.n[c] = int(ts.size()); T.ok[c] = true;
                        continue;
                    }
                    for (int k = j + 1; k <= idx; k++) {
                        const AmeacaDelta& d = pos.threat_delta(k);
                        const u16* f = d.f + (c == 1 ? d.na[0] + d.ns[0] : 0);
                        const i16* src = tacc[k - 1].v[c];
                        i16* dst = tacc[k].v[c];
                        ameacas_aplicar(src, dst, H, f, d.na[c], f + d.na[c], d.ns[c]);
                        CONTA((C_cols += d.na[c] + d.ns[c], conta_reuso(f, d.na[c], d.ns[c]), 0));
                        tacc[k].n[c] = tacc[k - 1].n[c] + d.na[c] - d.ns[c];
                        tacc[k].ok[c] = true;
                    }
                }
                CONTA((C_ev++, C_cur += T.n[0] + T.n[1]));
                // i16 modular é exacta se o valor final cabe: garantido até 64 ameaças por perspectiva (verificado ao carregar)
                if (T.n[0] <= NET.tmax && T.n[1] <= NET.tmax) {
                    const double cp = std::clamp(NET.v17 ? v17_head(a, us, b, &T) : v15_head(a, us, b, &T), -3000.0, 3000.0);
                    return int(cp);
                }
            }
            ameacas_indices(pos, ts, tn);
            for (int c = 0; c < 2; c++) {
                const std::vector<int>& L = (Color(c) == us) ? ts : tn;
                int sum[NNUE_MAX_H];
                for (int j = 0; j < H; j++) sum[j] = a.v[c][j];
                for (int f : L) {
                    const i16* col = &NET.TW[size_t(f) * H];
                    for (int j = 0; j < H; j++) sum[j] += col[j];
                }
                for (int j = 0; j < H; j++) t.v[c][j] = i16(std::clamp(sum[j], -32768, 32767));
            }
            const double cp = std::clamp(NET.v17 ? v17_head(t, us, b) : v15_head(t, us, b), -3000.0, 3000.0);
            return int(cp);
        }
        const double cp = std::clamp(NET.v17 ? v17_head(a, us, b) : v15_head(a, us, b), -3000.0, 3000.0);
        return int(cp);
    }
    const int H = NET.H;
    const i16* vu = a.v[us];
    const i16* vt = a.v[~us];
    // Sinais de ameaça: não tocam no acumulador incremental (dependem do tabuleiro todo, não só das
    // peças mexidas); a soma das colunas activas vem pré-calculada em TD e entra na camada de saída.
    const i16* du = nullptr;
    const i16* dt = nullptr;
    if (NET.threat_flags) {
        const int bits = threat_flag_bits(pos);
        const int mu = (bits >> (int(us) * NNUE_THREAT_FLAGS)) & 31;
        const int mt = (bits >> (int(~us) * NNUE_THREAT_FLAGS)) & 31;
        if (mu) du = &NET.TD[size_t(mu) * H];
        if (mt) dt = &NET.TD[size_t(mt) * H];
    }
    int b = 0;
    if (NET.buckets > 1) {
        b = (popcount(pos.pieces()) - 2) / 4;
        if (b < 0) b = 0;
        if (b >= NET.buckets) b = NET.buckets - 1;
    }
    const i16* w = &NET.W2[size_t(b) * 2 * H];
    i64 s = NET.B2[b];
    s += du ? output_half<true>(vu, du, w, H, NET.screlu) : output_half<false>(vu, nullptr, w, H, NET.screlu);
    s += dt ? output_half<true>(vt, dt, w + H, H, NET.screlu) : output_half<false>(vt, nullptr, w + H, H, NET.screlu);
    double cp = double(s) / ((NET.screlu ? 127.0 * 127.0 : 127.0) * 64.0) * NET.scale;
    if (NET.pair_h && NET.correction_nonzero) cp += correction(pos, a, b);
    if (NET.mlp1) cp += mlp_head(a, us, b);
    if (cp > 3000) cp = 3000;
    if (cp < -3000) cp = -3000;
    return int(cp);
}
