// Custo da camada de saída: evaluate() repetido na mesma posição (acumulador válido) — ns por chamada.
#include "../src/position.h"
#include "../src/nnue.h"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>
int main(int argc, char** argv) {
    init_bitboards(); Position::init();
    std::string err; if (!NET.load(argv[1], err)) { printf("rede: %s\n", err.c_str()); return 1; }
    std::ifstream f(argv[2]); std::string line; std::vector<std::string> fens;
    while (std::getline(f, line) && fens.size() < 500) fens.push_back(line);
    static NNUE nn; long long tot = 0; long calls = 0; volatile int sink = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (auto& fen : fens) {
        Position pos; pos.set_fen(fen); nn.reset(); sink += nn.evaluate(pos);
        for (int r = 0; r < 2000; r++) { sink += nn.evaluate(pos); calls++; }
    }
    double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / calls;
    printf("%.1f ns por avaliação (%ld chamadas)\n", ns, calls); return 0;
}
