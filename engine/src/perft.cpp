#include "movegen.h"
#include <chrono>
#include <cstdio>

u64 perft(Position& pos, int depth) {
    MoveList l;
    generate(pos, l, ALL);
    if (depth == 1) {
        u64 n = 0;
        for (Move m : l) n += pos.is_legal(m);
        return n;
    }
    u64 n = 0;
    for (Move m : l) {
        if (!pos.is_legal(m)) continue;
        pos.make_move(m);
        n += perft(pos, depth - 1);
        pos.unmake_move(m);
    }
    return n;
}

void divide(Position& pos, int depth) {
    MoveList l;
    generate_legal(pos, l);
    u64 total = 0;
    for (Move m : l) {
        pos.make_move(m);
        u64 n = depth > 1 ? perft(pos, depth - 1) : 1;
        pos.unmake_move(m);
        printf("%s: %llu\n", pos.move_to_uci(m).c_str(), (unsigned long long)n);
        total += n;
    }
    printf("total %llu\n", (unsigned long long)total);
}

// Posições e contagens públicas (chessprogramming.org, «Perft Results»).
struct PerftCase { const char* fen; int depth; u64 nodes; };
static const PerftCase SUITE[] = {
    {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", 6, 119060324ULL},
    {"r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", 5, 193690690ULL},
    {"8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 7, 178633661ULL},
    {"r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", 6, 706045033ULL},
    {"rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", 5, 89941194ULL},
    {"r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10", 5, 164075551ULL},
};

int perft_suite() {
    int fails = 0;
    u64 total = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (const auto& c : SUITE) {
        Position pos;
        pos.set_fen(c.fen);
        u64 n = perft(pos, c.depth);
        total += n;
        bool ok = n == c.nodes;
        fails += !ok;
        printf("%s d%d %llu %s\n", ok ? "OK  " : "FALHA", c.depth, (unsigned long long)n, c.fen);
    }
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("%s: %llu nós em %.2f s = %.1f M nós/s\n", fails ? "FALHOU" : "PASSOU", (unsigned long long)total, s, total / s / 1e6);
    return fails;
}
