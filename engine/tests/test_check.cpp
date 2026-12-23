// Equivalência exaustiva: gives_check(m, check_info()) == gives_check(m) para todos os lances legais.
// Posições: jogos aleatórios a partir de FEN variadas (roques, en passant, promoções, cravações, xeques descobertos).
// Controlo positivo: compilar com -DINJECTA para estragar o caso «xeque descoberto» e confirmar que o teste o apanha.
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
    const int jogos = argc > 1 ? atoi(argv[1]) : 2000;
    std::vector<std::string> fens = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
        "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
        "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
        "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
        "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1", "4k3/P7/8/8/8/8/p7/4K3 w - - 0 1",
        "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 2 3",
        "4k3/8/4N3/8/4R3/8/8/4K3 w - - 0 1", "3k4/8/8/K2pP2r/8/8/8/8 w - d6 0 1",
        "k7/8/8/8/2B5/8/4N3/K3R3 w - - 0 1", "1k6/1P6/8/8/8/8/6p1/K7 b - - 0 1"};
    std::mt19937_64 rng(20261024);
    long posicoes = 0, lances = 0, xeques = 0, difs = 0;
    for (int g = 0; g < jogos; g++) {
        Position pos; if (!pos.set_fen(fens[g % fens.size()])) { printf("FEN inválida: %s\n", fens[g % fens.size()].c_str()); return 2; }
        for (int ply = 0; ply < 200; ply++) {
            posicoes++;
            MoveList l; generate_legal(pos, l);
            if (l.n == 0) break;
            Position::CheckInfo ci = pos.check_info();
#ifdef INJECTA
            ci.disc = 0;
#endif
            for (int i = 0; i < l.n; i++) {
                bool a = pos.gives_check(l.m[i], ci), b = pos.gives_check(l.m[i]);
                lances++; xeques += b;
                if (a != b && difs++ < 10) printf("DIFERE fen=%s lance=%s nova=%d ref=%d\n", pos.fen().c_str(), pos.move_to_uci(l.m[i]).c_str(), a, b);
            }
            pos.make_move(l.m[rng() % l.n]);
            if (pos.is_draw(0) && ply > 100) break;
        }
    }
    printf("posições %ld, lances legais %ld, xeques pela ref %ld, diferenças %ld\n", posicoes, lances, xeques, difs);
    return difs ? 1 : 0;
}
