#include "ameacas.h"
#include "movegen.h"
#include "nnue.h"
#include "tt.h"
#include <iostream>
#include <cstdio>
#include <cstring>
#include <string>
#include <chrono>
#include <algorithm>

// evalarvore: árvore aleatória com os acessos da pesquisa; cada avaliação comparada com um refresh do zero.
struct Arvore {
    NNUE inc, ref;
    Arvore() { ref.forcar_completo = true; }
    u64 rs = 98765;
    long checks = 0, bad = 0, c_longa = 0, c_media = 0, c_regresso = 0, c_nulo = 0, c_irmao = 0;
    int ultima_aval[1100];   // por nível: o nível do antepassado avaliado mais fundo nesse caminho
    u64 rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
    void check(Position& pos, int ply, long& contador) {
        const int cadeia = ply - ultima_aval[ply];
        int a = inc.evaluate(pos);
        ref.reset(); int b = ref.evaluate(pos);
        checks++; contador++;
        if (cadeia > 24) c_longa++; else if (cadeia > 1) c_media++;
        if (a != b) { bad++; if (bad < 5) printf("diferença %d vs %d (cadeia %d) em %s\n", a, b, cadeia, pos.fen().c_str()); }
        ultima_aval[ply] = ply;
    }
    void walk(Position& pos, int ply, int depth) {
        long nada = 0;
        if (depth == 0) { check(pos, ply, nada); return; }
        if (rnd() % 8 == 0) check(pos, ply, nada);       // a maior parte dos nós não avalia: cadeias longas
        MoveList l; generate_legal(pos, l);
        if (!l.size()) { check(pos, ply, nada); return; }
        const int filhos = rnd() % 10 < 7 ? 1 : 2;       // quase sempre uma linha, às vezes um ramo irmão
        for (int k = 0; k < filhos; k++) {
            if (k > 0) c_irmao++;                          // o irmão reutiliza o mesmo nível da pilha
            const Move m = l.m[rnd() % l.size()];
            pos.make_move(m); inc.invalidate(pos.stack_size());
            ultima_aval[ply + 1] = ultima_aval[ply];
            walk(pos, ply + 1, depth - 1);
            pos.unmake_move(m);
            // regresso: o pai é avaliado depois de os filhos terem mexido (ou invalidado) os intermédios
            if (rnd() % 3 == 0) check(pos, ply, c_regresso);
        }
        if (!pos.in_check() && rnd() % 5 == 0) {
            pos.make_null(); inc.invalidate(pos.stack_size());
            ultima_aval[ply + 1] = ultima_aval[ply];
            check(pos, ply + 1, c_nulo);                   // comparado DENTRO do lance nulo
            walk(pos, ply + 1, depth / 2);
            pos.unmake_null();
        }
    }
};

u64 perft(Position& pos, int depth);
void divide(Position& pos, int depth);
int perft_suite();
int uci_loop(int argc, char** argv);
int datagen(const char* out_path, long games, u64 nodes, u64 seed);
extern TT TTABLE;
void init_search();

int main(int argc, char** argv) {
    init_bitboards();
    ameacas_init();
    Position::init();
    init_search();
    if (argc > 1 && !strcmp(argv[1], "perftsuite")) return perft_suite();
    if (argc > 3 && !strcmp(argv[1], "perft")) {
        // perft PROF "FEN..."
        Position pos;
        if (!pos.set_fen(argv[3])) { printf("fen inválida\n"); return 1; }
        printf("%llu\n", (unsigned long long)perft(pos, atoi(argv[2])));
        return 0;
    }
    if (argc > 3 && !strcmp(argv[1], "divide")) {
        Position pos;
        if (!pos.set_fen(argv[3])) { printf("fen inválida\n"); return 1; }
        divide(pos, atoi(argv[2]));
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "evalfens")) {
        // evalfens REDE < fens  — uma nota por linha (prova contra a V8 e contra o Python)
        std::string err;
        if (!NET.load(argv[2], err)) { printf("rede: %s\n", err.c_str()); return 1; }
        static NNUE nn;
        std::string line;
        Position pos;
        while (std::getline(std::cin, line)) {
            if (!pos.set_fen(line)) { printf("?\n"); continue; }
            nn.reset();
            printf("%d\n", nn.evaluate(pos));
        }
        return 0;
    }
    if (argc > 3 && !strcmp(argv[1], "evalinc")) {
        // evalinc REDE N — N partidas aleatórias de 120 plies: incremental == refazer, lance a lance
        std::string err;
        if (!NET.load(argv[2], err)) { printf("rede: %s\n", err.c_str()); return 1; }
        static NNUE inc, ref;
        ref.forcar_completo = true;
        u64 rs = 12345; auto rnd = [&]() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; };
        int games = atoi(argv[3]); long checks = 0, bad = 0;
        for (int g = 0; g < games; g++) {
            Position pos; pos.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
            inc.reset(); inc.evaluate(pos);
            for (int ply = 0; ply < 120; ply++) {
                MoveList l; generate_legal(pos, l);
                if (!l.size()) break;
                Move m = l.m[rnd() % l.size()];
                pos.make_move(m); inc.invalidate(pos.stack_size());
                if (rnd() % 3 == 0) { pos.make_null(); inc.invalidate(pos.stack_size()); inc.evaluate(pos); pos.unmake_null(); }
                int a = inc.evaluate(pos);
                ref.reset(); int b = ref.evaluate(pos);
                checks++; if (a != b) { bad++; if (bad < 5) printf("diferença %d vs %d em %s\n", a, b, pos.fen().c_str()); }
            }
        }
        printf("%s: %ld avaliações, %ld diferentes\n", bad ? "FALHOU" : "PASSOU", checks, bad);
        return bad != 0;
    }
    if (argc > 2 && !strcmp(argv[1], "indices")) {
        // indices REDE < fens — as entradas activas que o motor usa, para comparar com ferramentas/indexacao_v10.py:
        // uma linha por FEN: "w i1 i2 ... | b j1 j2 ..." (perspectiva branca e preta, ordenadas, sem ameaças).
        std::string err;
        if (!NET.load(argv[2], err)) { printf("rede: %s\n", err.c_str()); return 1; }
        std::string line; Position pos;
        while (std::getline(std::cin, line)) {
            if (!pos.set_fen(line)) { printf("?\n"); continue; }
            for (int c = 0; c < 2; c++) {
                const int key = king_key(Color(c), pos.king_sq(Color(c)));
                std::vector<int> v;
                u64 occ = pos.pieces();
                while (occ) { int sq = pop_lsb(occ); v.push_back(feature(Color(c), pos.piece_on(sq), sq, key)); }
                std::sort(v.begin(), v.end());
                printf("%s", c == 0 ? "w" : " | b");
                for (int x : v) printf(" %d", x);
            }
            printf("\n");
        }
        return 0;
    }
    if (argc > 3 && !strcmp(argv[1], "evalarvore")) {
        // evalarvore REDE N — prova dirigida do caminho incremental como a pesquisa o usa (auditoria V9-214):
        // N árvores aleatórias de profundidade 20-40 com ramos irmãos, cadeias longas sem avaliar (incl. > 24),
        // regresso a níveis intermédios e lance nulo comparado lá dentro. Refresh do zero como referência.
        std::string err;
        if (!NET.load(argv[2], err)) { printf("rede: %s\n", err.c_str()); return 1; }
        static Arvore t;
        const int arvores = atoi(argv[3]);
        for (int g = 0; g < arvores; g++) {
            Position pos; pos.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
            t.inc.reset();
            t.ultima_aval[0] = 0;
            long raiz = 0;
            t.check(pos, 0, raiz);
            t.walk(pos, 0, 20 + int(t.rnd() % 21));
        }
        printf("%s: %ld avaliações, %ld diferentes | cobertura: cadeia>24 %ld, cadeia 2-24 %ld, regresso %ld, "
               "dentro do nulo %ld, ramos irmãos %ld\n", t.bad ? "FALHOU" : "PASSOU", t.checks, t.bad,
               t.c_longa, t.c_media, t.c_regresso, t.c_nulo, t.c_irmao);
        return t.bad != 0;
    }
    if (argc > 3 && !strcmp(argv[1], "tempoaval")) {
        // tempoaval REDE N — custo da avaliação incremental, sem pesquisa, nas mesmas N partidas aleatórias
        // do evalinc. Os lances não dependem da rede: todas as redes vêem exactamente as mesmas posições.
        // Corre duas vezes a mesma sequência (com e sem avaliar) e desconta a geração de lances.
        std::string err;
        if (!NET.load(argv[2], err)) { printf("rede: %s\n", err.c_str()); return 1; }
        static NNUE inc;
        const int games = atoi(argv[3]);
        auto passa = [&](bool avaliar, long& evals) {
            u64 rs = 12345; auto rnd = [&]() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; };
            long sink = 0; evals = 0;
            auto t0 = std::chrono::steady_clock::now();
            for (int g = 0; g < games; g++) {
                Position pos; pos.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
                inc.reset();
                if (avaliar) { sink += inc.evaluate(pos); evals++; }
                for (int ply = 0; ply < 120; ply++) {
                    MoveList l; generate_legal(pos, l);
                    if (!l.size()) break;
                    pos.make_move(l.m[rnd() % l.size()]); inc.invalidate(pos.stack_size());
                    if (rnd() % 3 == 0) {
                        pos.make_null(); inc.invalidate(pos.stack_size());
                        if (avaliar) { sink += inc.evaluate(pos); evals++; }
                        pos.unmake_null();
                    }
                    if (avaliar) { sink += inc.evaluate(pos); evals++; }
                }
            }
            auto t1 = std::chrono::steady_clock::now();
            if (sink == 42) printf(" ");   // impede o compilador de apagar as avaliações
            return std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
        };
        long e0, e1;
        long long base = passa(false, e0), com = passa(true, e1);
        printf("tempoaval: %ld avaliações, %.1f ns/avaliação (já sem a geração de lances)\n", e1, double(com - base) / e1);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "ameacas")) {
        // ameacas < "fen | cp | res" > "fen | cp | res | BITS" — sinais de ameaça pré-calculados para o treinador.
        // Linha que não seja FEN válido passa sem o 4.º campo (o treinador descarta-a).
        std::ios::sync_with_stdio(false);
        std::string line; Position pos;
        while (std::getline(std::cin, line)) {
            size_t bar = line.find(" | ");
            if (bar == std::string::npos || !pos.set_fen(line.substr(0, bar))) { std::cout << line << '\n'; continue; }
            std::cout << line << " | " << threat_flag_bits(pos) << '\n';
        }
        return 0;
    }
    if (argc > 5 && !strcmp(argv[1], "datagen")) {
        std::string err;
        const char* r = getenv("BOTKILL_REDE");
        if (!r || !NET.load(r, err)) { printf("datagen: defina BOTKILL_REDE (%s)\n", err.c_str()); return 1; }
        TTABLE.resize(16);
        return datagen(argv[2], atol(argv[3]), strtoull(argv[4], nullptr, 10), strtoull(argv[5], nullptr, 10));
    }
    return uci_loop(argc, argv);
}
