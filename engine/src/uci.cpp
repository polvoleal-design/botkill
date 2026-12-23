#include "ameacas.h"
#include "search.h"
#include "syzygy.h"
#include <cstdio>
#include <iostream>
#include <sstream>
#include <thread>
#include <pthread.h>
#include <functional>
#include <vector>
#include <algorithm>

static Position POS;
static std::vector<Worker*> WORKERS;
static int N_THREADS = 1;
static void set_threads(int n) {
    n = std::max(1, n);
    while ((int)WORKERS.size() < n) WORKERS.push_back(new Worker());
    N_THREADS = n;
}
// fio de procura com pilha grande (no macOS um std::thread só tem 512 KB)
struct BigThread {
    pthread_t t; bool live = false; std::function<void()> fn;
    static void* run(void* p) { static_cast<BigThread*>(p)->fn(); return nullptr; }
    void start(std::function<void()> f) {
        fn = std::move(f);
        pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 64 * 1024 * 1024);
        pthread_create(&t, &a, &BigThread::run, this); pthread_attr_destroy(&a); live = true;
    }
    bool joinable() const { return live; }
    void join() { if (live) { pthread_join(t, nullptr); live = false; } }
};
static BigThread SEARCH_THREAD;
static std::string EVAL_FILE;

static void wait_search() { if (SEARCH_THREAD.joinable()) SEARCH_THREAD.join(); }

static bool load_net(const std::string& path) {
    std::string err;
    if (!NET.load(path, err)) { printf("info string rede: %s (%s)\n", err.c_str(), path.c_str()); fflush(stdout); return false; }
    EVAL_FILE = path;
    printf("info string rede %s (%dx%d, %d baldes, %s)\n", path.c_str(), 768, NET.H, NET.buckets, NET.screlu ? "SCReLU" : "CReLU");
    if (NET.pair_h) printf("info string XZ12 pares %d combinacao %d\n", NET.pair_h, NET.mix_h);
    fflush(stdout);
    return true;
}

static void set_position(std::istringstream& in) {
    std::string tok, fen;
    in >> tok;
    if (tok == "startpos") { fen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"; in >> tok; }
    else if (tok == "fen") { while (in >> tok && tok != "moves") fen += tok + " "; }
    POS.set_fen(fen);
    if (tok == "moves")
        while (in >> tok) {
            Move m = POS.uci_to_move(tok);
            if (m.is_null()) break;
            POS.make_move(m);
            // a posição de partida da procura não precisa da pilha toda: recomeça-se a partir do FEN
            if (POS.stack_size() > 900) { std::string f = POS.fen(); POS.set_fen(f); }
        }
}

static const char* BENCH[] = {
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
    "r1bq1rk1/pp2bppp/2n1pn2/2pp4/3P1B2/2PBPN2/PP1N1PPP/R2QK2R w KQ - 0 8",
    "2rr2k1/1b3pp1/p3pn1p/1p2q3/3N4/P1B1P2P/1P1Q1PP1/R2R2K1 w - - 0 24",
    "r2q1rk1/1bppbppp/p1n2n2/1p2p3/4P3/1B1P1N2/PPPN1PPP/R1BQR1K1 b - - 4 9",
    "8/5pk1/6p1/3P3p/2p4P/2P3P1/5PK1/8 w - - 0 45",
    "r4rk1/pp3ppp/2n1b3/q1pp4/3P4/P1P1PN2/2Q2PPP/R3KB1R w KQ - 0 14",
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
    "4rrk1/pp1n3p/3q2pQ/2p1pb2/2PP4/2P3N1/P2B2PP/4RRK1 b - - 7 19",
    "r3r1k1/2p2ppp/p1p1bn2/8/1q2P3/2NPQN2/PPP3PP/R4RK1 b - - 2 15",
    "6k1/6p1/6Pp/ppp5/3pn2P/1P3K2/1PP2P2/3N4 b - - 0 1",
    "3b4/5kp1/1p1p1p1p/pP1PpP1P/P1P1P3/3KN3/8/8 w - - 0 1",
    "2K5/p7/7P/5pR1/8/5k2/r7/8 w - - 0 1",
};

static void bench(int depth) {
    static Worker* wp = new Worker();
    Worker& w = *wp;
    w.silent = true;
    u64 total = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (const char* f : BENCH) {
        Position p; p.set_fen(f);
        TTABLE.clear(); w.clear();
        Limits l; l.depth = depth;
        STOP = false;
        total += w.go(p, l, false).nodes;
    }
    i64 ms = std::max<i64>(1, elapsed_ms(t0));
    printf("bench: %llu nós %lld ms %llu nós/s\n", (unsigned long long)total, (long long)ms, (unsigned long long)(total * 1000 / ms));
    fflush(stdout);
}

int uci_loop(int argc, char** argv) {
    TTABLE.resize(16);
    set_threads(1);
    if (const char* e = getenv("BOTKILL_REDE")) load_net(e);
    if (argc > 1 && std::string(argv[1]) == "bench") {
        // corre num fio com pilha grande, como a procura normal
        BigThread b; b.start([&]() { bench(argc > 2 ? atoi(argv[2]) : 12); }); b.join(); return 0;
    }
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        std::string cmd;
        in >> cmd;
        if (cmd == "uci") {
            printf("id name BOTKILL V12 experimental\nid author XIZOV\n");
            printf("option name Hash type spin default 16 min 1 max 65536\n");
            printf("option name Move Overhead type spin default %d min 0 max 5000\n", MOVE_OVERHEAD);
            printf("option name Threads type spin default 1 min 1 max 256\n");
            printf("option name EvalFile type string default %s\n", EVAL_FILE.empty() ? "<vazio>" : EVAL_FILE.c_str());
            printf("option name SyzygyPath type string default <vazio>\n");
            for (auto& t : tune_params()) printf("option name %s type spin default %d min %d max %d\n", t.name.c_str(), *t.ptr, t.min, t.max);
            printf("uciok\n");
        } else if (cmd == "isready") {
            printf("readyok\n");
        } else if (cmd == "ucinewgame") {
            wait_search(); TTABLE.clear();
            for (auto* w : WORKERS) w->clear();
        } else if (cmd == "setoption") {
            std::string tok, name, value;
            in >> tok;   // name
            while (in >> tok && tok != "value") name += (name.empty() ? "" : " ") + tok;
            std::getline(in, value);
            if (!value.empty() && value[0] == ' ') value.erase(0, 1);
            wait_search();
            if (name == "Hash") TTABLE.resize(std::max(1, atoi(value.c_str())));
            else if (name == "EvalFile") load_net(value);
            else if (name == "Threads") set_threads(atoi(value.c_str()));
            else if (name == "Move Overhead") MOVE_OVERHEAD = std::clamp(atoi(value.c_str()), 0, 5000);
            else if (name == "SyzygyPath") { bool ok = TB::init(value); printf("info string syzygy %s: %d peças\n", ok ? "ok" : "sem tabelas", TB::largest()); }
            else {
                for (auto& t : tune_params()) if (t.name == name) *t.ptr = atoi(value.c_str());
                init_search();
            }
        } else if (cmd == "position") {
            wait_search(); set_position(in);
        } else if (cmd == "go") {
            wait_search();
            if (!NET.H) { printf("info string sem rede: setoption name EvalFile value <ficheiro>\n"); fflush(stdout); }
            Limits l;
            std::string tok;
            while (in >> tok) {
                if (tok == "wtime") in >> l.time[WHITE];
                else if (tok == "btime") in >> l.time[BLACK];
                else if (tok == "winc") in >> l.inc[WHITE];
                else if (tok == "binc") in >> l.inc[BLACK];
                else if (tok == "movestogo") in >> l.movestogo;
                else if (tok == "depth") in >> l.depth;
                else if (tok == "nodes") in >> l.nodes;
                else if (tok == "movetime") in >> l.movetime;
                else if (tok == "infinite") l.infinite = true;
            }
            STOP = false;
            Position root = POS;
            int nt = N_THREADS;
            SEARCH_THREAD.start([root, l, nt]() mutable {
                // Lazy SMP: cada fio faz a mesma busca por inteiro, partilhando só a TT (sem tranca,
                // de propósito — a corrida entre escritas é inofensiva e é o que dá a diversidade).
                // Só o fio principal (0) imprime "info"; no fim escolhe-se quem chegou mais fundo.
                std::vector<SearchResult> res(nt);
                std::vector<BigThread> helpers(nt > 1 ? nt - 1 : 0);
                for (int i = 1; i < nt; i++) {
                    Worker* w = WORKERS[i];
                    helpers[i - 1].start([w, root, l, i, &res]() mutable {
                        w->silent = true;
                        res[i] = w->go(root, l, false);
                    });
                }
                res[0] = WORKERS[0]->go(root, l, true);
                for (auto& h : helpers) h.join();
                int best = 0;
                for (int i = 1; i < nt; i++)
                    if (res[i].depth > res[best].depth ||
                        (res[i].depth == res[best].depth && std::abs(res[i].score) > std::abs(res[best].score)))
                        best = i;
                printf("bestmove %s\n", root.move_to_uci(res[best].best).c_str());
                fflush(stdout);
            });
        } else if (cmd == "stop") {
            STOP = true; wait_search();
        } else if (cmd == "quit") {
            STOP = true; wait_search(); break;
        } else if (cmd == "ameacas") {
            // ameaças stm|ntm (sem os pares); com uma rede XZ17, também |pares stm|pares ntm (0..4559), como o V17_INDICES do treinador
            std::vector<int> st, nt, ps, pn;
            ameacas_indices(POS, st, nt);
            st.erase(std::remove_if(st.begin(), st.end(), [](int x) { return x >= AMEACAS_N; }), st.end());
            nt.erase(std::remove_if(nt.begin(), nt.end(), [](int x) { return x >= AMEACAS_N; }), nt.end());
            auto imprime = [](std::vector<int>& v, bool sep) {
                std::sort(v.begin(), v.end());
                if (sep) printf("|");
                for (size_t i = 0; i < v.size(); i++) printf(i ? ",%d" : "%d", v[i]);
            };
            imprime(st, false); imprime(nt, true);
            if (PEOES_ON) { peoes_indices(POS, ps, pn); imprime(ps, true); imprime(pn, true); }
            printf("\n"); fflush(stdout);
        } else if (cmd == "eval") {
            static NNUE* n = new NNUE();
            n->reset();
            printf("%d\n", NET.H ? n->evaluate(POS) : 0);
        } else if (cmd == "bench") {
            int d = 12; in >> d; wait_search(); BigThread b; b.start([d]() { bench(d); }); b.join();
        } else if (cmd == "spsa") {
            for (auto& t : tune_params())
                printf("%s, int, %d, %d, %d, %d, 0.002\n", t.name.c_str(), *t.ptr, t.min, t.max, t.step);
        }
        fflush(stdout);
    }
    wait_search();
    return 0;
}
