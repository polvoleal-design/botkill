// Equivalência exaustiva: is_pseudo_legal (directa) == is_pseudo_legal_ref (geração completa).
// Para cada posição visitada por jogos aleatórios, testa TODAS as combinações origem x destino x tipo de lance.
#include "../src/position.h"
#include "../src/movegen.h"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    init_bitboards();
    Position::init();
    const int jogos = argc > 1 ? atoi(argv[1]) : 300;
    std::vector<std::string> fens = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
        "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
        "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
        "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
        "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1", "4k3/P7/8/8/8/8/p7/4K3 w - - 0 1",
        "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 2 3"};
    std::mt19937_64 rng(12345);
    long posicoes = 0, testes = 0, aceites = 0, difs = 0;
    static const int FL[] = {MF_QUIET, MF_DOUBLE, MF_KCASTLE, MF_QCASTLE, MF_CAPTURE, MF_EP, MF_PN, MF_PB, MF_PR, MF_PQ, MF_PNC, MF_PBC, MF_PRC, MF_PQC};
    for (int g = 0; g < jogos; g++) {
        Position pos; pos.set_fen(fens[g % fens.size()]);
        for (int ply = 0; ply < 160; ply++) {
            posicoes++;
            for (int f = 0; f < 64; f++) for (int t = 0; t < 64; t++) for (int fl : FL) {
                Move m(f, t, fl);
                bool a = pos.is_pseudo_legal(m), b = pos.is_pseudo_legal_ref(m);
                testes++; aceites += b;
                if (a != b) { if (difs++ < 10) printf("DIFERE fen=%s from=%d to=%d flag=%d nova=%d ref=%d\n", pos.fen().c_str(), f, t, fl, a, b); }
            }
            MoveList l; generate_legal(pos, l);
            if (l.n == 0) break;
            pos.make_move(l.m[rng() % l.n]);
        }
    }
    printf("posições %ld, testes %ld, aceites pela ref %ld, diferenças %ld\n", posicoes, testes, aceites, difs);
    return difs ? 1 : 0;
}
