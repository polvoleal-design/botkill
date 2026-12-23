// BOTKILL V9 — geração de dados para a rede (auto-jogo a nós fixos).
// Linha: "FEN | nota (lado que joga) | resultado (brancas: 1 / 0,5 / 0)" — o formato do treinador do projecto.
// Uso: botkill-v9 datagen SAIDA PARTIDAS NOS SEMENTE   (rede: BOTKILL_REDE; tabelas opcionais: BOTKILL_SYZYGY)
#include "search.h"
#include "syzygy.h"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

int datagen(const char* out_path, long games, u64 nodes, u64 seed) {
    if (const char* s = getenv("BOTKILL_SYZYGY")) TB::init(s);
    FILE* out = fopen(out_path, "a");
    if (!out) { printf("não abre %s\n", out_path); return 1; }
    std::mt19937_64 rng(seed);
    Worker* w = new Worker();
    w->silent = true;
    long written = 0, played = 0;
    auto t0 = std::chrono::steady_clock::now();
    struct Rec { std::string fen; int score; };
    std::vector<Rec> recs;
    while (played < games) {
        Position pos;
        pos.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
        // abertura aleatória: 8 ou 9 lances legais ao acaso
        int rp = 8 + int(rng() % 2);
        bool ok = true;
        for (int i = 0; i < rp; i++) {
            MoveList l; generate_legal(pos, l);
            if (!l.size()) { ok = false; break; }
            pos.make_move(l.m[rng() % l.size()]);
        }
        if (!ok) continue;
        { MoveList l; generate_legal(pos, l); if (!l.size()) continue; }
        TTABLE.clear(); w->clear();
        // descarta aberturas já desequilibradas
        { Position p = pos; Limits l; l.nodes = 5000; STOP = false; SearchResult r = w->go(p, l, false); if (std::abs(r.score) > 400) continue; }
        recs.clear();
        double result = -1;
        int win_streak = 0, draw_streak = 0, ply = 0;
        for (;;) {
            MoveList l; generate_legal(pos, l);
            if (!l.size()) { result = pos.in_check() ? (pos.side_to_move() == WHITE ? 0.0 : 1.0) : 0.5; break; }
            if (pos.is_draw(0)) { result = 0.5; break; }
            int wdl;
            if (TB::largest() && popcount(pos.pieces()) <= TB::largest() && TB::probe_wdl(pos, wdl)) {
                int stm = wdl >= 2 ? 1 : (wdl <= -2 ? -1 : 0);
                int white = pos.side_to_move() == WHITE ? stm : -stm;
                result = white > 0 ? 1.0 : (white < 0 ? 0.0 : 0.5);
                break;
            }
            Position p = pos;
            Limits lim; lim.nodes = nodes;
            STOP = false;
            SearchResult r = w->go(p, lim, false);
            if (r.best.is_null()) { result = 0.5; break; }
            int sc = r.score;
            // posição calma: sem xeque e o melhor lance não é captura nem promoção
            if (!pos.in_check() && !r.best.is_capture() && !r.best.is_promo() && std::abs(sc) < 3000)
                recs.push_back({pos.fen(), sc});
            int white_sc = pos.side_to_move() == WHITE ? sc : -sc;
            win_streak = std::abs(sc) >= 2000 ? win_streak + 1 : 0;
            draw_streak = (ply >= 80 && std::abs(sc) <= 10) ? draw_streak + 1 : 0;
            if (win_streak >= 5) { result = white_sc > 0 ? 1.0 : 0.0; break; }
            if (draw_streak >= 10 || ply >= 400) { result = 0.5; break; }
            pos.make_move(r.best);
            ply++;
            // a pilha de estados da posição tem limite: recomeça do FEN quando cresce
            if (pos.stack_size() > 900) { std::string f = pos.fen(); pos.set_fen(f); }
        }
        for (auto& x : recs) fprintf(out, "%s | %d | %.1f\n", x.fen.c_str(), x.score, result);
        written += long(recs.size());
        played++;
        if (played % 100 == 0) {
            fflush(out);
            double s = std::max<i64>(1, elapsed_ms(t0)) / 1000.0;
            fprintf(stderr, "%ld partidas, %ld posições, %.0f pos/s\n", played, written, written / s);
        }
    }
    fclose(out);
    return 0;
}
