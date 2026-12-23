// BOTKILL V9 — todos os números da procura num só sítio, todos afináveis.
// Cada TUNE vira uma opção UCI (setoption name <nome> value <v>) e entra na lista do SPSA.
// Os valores iniciais são pontos de partida conhecidos dos motores modernos; quem decide é o SPSA.
#pragma once
#include <string>
#include <vector>

struct TuneParam {
    std::string name;
    int* ptr;
    int def, min, max, step;
};
std::vector<TuneParam>& tune_params();
struct TuneReg {
    TuneReg(const char* n, int* p, int d, int lo, int hi, int st) { tune_params().push_back({n, p, d, lo, hi, st}); }
};
#define TUNE(name, def, lo, hi, step) \
    inline int name = def;            \
    inline TuneReg name##_reg{#name, &name, def, lo, hi, step}

namespace P {
// Liga o conjunto coerente; omissão sem alteração da política de referência.
TUNE(gear_on, 0, 0, 1, 1);
// Primeiro elo: a futilidade usa o plano executável no regime já protegido.
// Fora desse regime mantém-se a referência. Ainda sem prova de força.
TUNE(links_on, 0, 0, 1, 1);
TUNE(links_trace, 0, 0, 1, 1);
// tempo
TUNE(tm_soft_pct, 60, 30, 100, 5);       // % do alvo base para o limite suave
TUNE(tm_hard_pct, 300, 150, 500, 25);    // % do alvo base para o limite duro
TUNE(tm_inc_pct, 80, 40, 100, 5);
TUNE(tm_base_div, 20, 10, 40, 2);        // fracção do relógio por lance (1/x)
TUNE(tm_node_base, 150, 100, 220, 10);   // gestão por fracção de nós no melhor lance
TUNE(tm_node_scale, 170, 80, 250, 10);
TUNE(tm_fall_k, 60, 0, 200, 10);         // +k/10000 por cp que a nota cai face à iteração anterior (momento crítico)
TUNE(tm_fall_max, 170, 100, 250, 10);    // tecto do factor de queda (%)
TUNE(tm_instab, 60, 0, 200, 10);         // +x% por mudança recente do melhor lance
// janela de aspiração
TUNE(asp_delta, 12, 5, 40, 2);
TUNE(asp_min_depth, 5, 3, 8, 1);
// avaliação: escala por fase (nota x esc/1024; ≥28 peças = 1024) — falhanço medido: optimismo nos finais
TUNE(esc_8, 430, 250, 1024, 32);         // ≤8 peças
TUNE(esc_13, 512, 300, 1024, 32);
TUNE(esc_20, 696, 400, 1024, 32);
TUNE(esc_on, 0, 0, 1, 1);         // rejeitada por SPRT (-14,0 Elo, 2404 jogos) — omissão desligada
TUNE(r50_damp, 200, 100, 400, 20);       // nota x (r50_damp - regra50) / r50_damp
TUNE(eval_mult, 100, 50, 250, 10);       // nota da rede x eval_mult/100 (a rede rápida fala a 0,57x da escala do SPSA)
// Candidatas 23/10 (comuns a Stockfish, Coda e Sirius 9). Omissão 0 = V12 final, nós iguais.
TUNE(dds_on, 0, 0, 1, 1);                 // re-pesquisa após LMR: +1 se muito acima do melhor, -1 se abaixo
TUNE(dd_base, 40, 10, 80, 5);
TUNE(dd_depth, 140, 32, 384, 16);         // /64 por meio-lance de profundidade nova
TUNE(ds_margin, 8, 2, 20, 1);
TUNE(se_neg2, 0, 0, 1, 1);                // singular: tt_score >= beta -> extensão -2 (+1 em PV), em vez de -1
TUNE(rfp_quad, 0, 0, 40, 1);              // 07/11 (Stormphrax): margem RFP += rfp_quad*prof^2/8 (0 = desligado)
TUNE(tm_sp_on, 0, 0, 1, 1);               // 07/11 (Stormphrax 8.0.0): estabilidade do melhor lance + tendência da nota (média móvel 1/8) em vez de max(queda, instabilidade)
TUNE(hindsight_on, 0, 0, 1, 1);           // 07/11 (do Stormphrax 8.0.0): reduz 1 nível se o pai foi reduzido >= 2 e a soma das notas estáticas >= margem
TUNE(tt_r50_fix, 0, 0, 1, 1);             // 08/11 (Álvaro): a TT guarda a nota antes da regra50 e amortece com o contador actual (a chave não tem regra50)
TUNE(corr_inc, 0, 0, 1, 1);               // 08/11 (Álvaro): correcção por incremento com gravidade (não decai para 0 quando o erro residual é 0)
TUNE(hindsight_margin, 202, 100, 400, 15);
TUNE(iir_wide, 0, 0, 1, 1);               // IIR também com lance TT raso (tt_depth <= depth-5) e em todos os nós
// Ordenação dos calmos à Stockfish (movepick.cpp, score<QUIETS>). Omissão 0 = V12 final.
TUNE(ord_threat, 0, 0, 1, 1);             // +valor x mult ao fugir de casa atacada por peça menor; - ao entrar
TUNE(ord_threat_mult, 20, 0, 40, 2);
TUNE(ord_check, 0, 0, 1, 1);              // bónus para lance calmo que dá xeque directo e não perde material
TUNE(ord_check_bonus, 16384, 0, 32768, 1024);
TUNE(ord_check_see, 40, 0, 150, 10);      // limiar SEE (= -75 do Stockfish, peão 208 -> peão 100)
TUNE(ord_main2, 0, 0, 1, 1);              // história principal com peso 2
// Alavancas de profundidade à Stockfish (search.cpp passos 9, 10, 16, 18). Valores do SF x0,48
// (peão interno SF = 208, nosso ~100). Omissão 0 = V12 final.
TUNE(rfp_sf, 0, 0, 1, 1);                 // RFP até prof. < rfp_sf_depth, só sem lance TT calmo e fora de ttPv
TUNE(rfp_sf_depth, 19, 8, 24, 1);
TUNE(rfp_sf_m0, 22, 10, 40, 2);           // margem por nível = min(m0 + m1*prof, mmax) - nohit*(sem TT)
TUNE(rfp_sf_m1, 2, 0, 6, 1);
TUNE(rfp_sf_mmax, 41, 20, 80, 3);
TUNE(rfp_sf_nohit, 10, 0, 30, 2);
TUNE(rfp_sf_impr, 2789, 1000, 4000, 200); // /1024 do multiplicador, retirado quando melhora
TUNE(nmp_sf, 0, 0, 1, 1);                 // nulo só em nós de corte, R = r0 + prof/3 + (estática-beta)/ediv
TUNE(nmp_sf_r0, 7, 4, 9, 1);
TUNE(nmp_sf_ediv, 123, 60, 250, 10);
TUNE(nmp_sf_base, 175, 50, 300, 15);      // estática >= beta - dm*prof - im*melhora + base
TUNE(nmp_sf_dm, 6, 2, 12, 1);
TUNE(nmp_sf_im, 23, 0, 60, 5);
TUNE(lmr_cut_bump, 0, 0, 4, 1);           // meios-lances extra de LMR em nós de corte (SF: ~3,9)
TUNE(se_neg3, 0, 0, 1, 1);                // singular falhada: -3 se tt_score >= beta ou nó de corte
// Mais ordenação à Stockfish. Omissão 0 = V12 final.
TUNE(cont36, 0, 0, 1, 1);                 // continuação de 3 e 6 lances atrás (pesos SF 145/520 e 209/520)
TUNE(pawn_hist_on, 0, 0, 1, 1);           // história por estrutura de peões, peso 2 na ordenação
// LMR com ameaças e pressão no rei (Coda: 0,24 lance por peça nossa atacada por peão, 0,13 por casa
// do rei atacada). Alívio em centésimos de lance, arredondado ao lance inteiro. Omissão 0 = V12 final.
TUNE(lmr_thr_on, 0, 0, 1, 1);
TUNE(lmr_thr_k, 24, 0, 60, 4);            // centésimos de lance por peça nossa atacada por peão
TUNE(lmr_kp_k, 13, 0, 40, 3);             // centésimos de lance por casa da zona do rei atacada
TUNE(lmr_thr_max, 2, 1, 3, 1);            // alívio máximo (lances)
// Lote A do top (TOPO-DIFERENCAS-20261024.md). Omissão 0 = V12 final.
TUNE(eval_hist_on, 0, 0, 1, 1);           // história do lance calmo anterior pelo salto da nota (SF/Reckless/Obsidian)
TUNE(eval_hist_mult, 11, 2, 24, 2);       // peso do bónus (SF: 11)
TUNE(tt_cut_par, 0, 0, 1, 1);             // corte da TT só com paridade de cutnode (ou depth>4) e rule50<96 (SF)
TUNE(tt_cut_malus, 0, 0, 1, 1);           // corte da TT por lance calmo: castiga o calmo anterior (pai com <4 lances)
TUNE(cont_lmr_on, 0, 0, 1, 1);            // história de continuação actualizada após a pesquisa reduzida confirmada
// avaliação: correcção
TUNE(corr_pawn_w, 128, 0, 256, 16);
TUNE(corr_np_w, 128, 0, 256, 16);
// V13: mais tabelas de correcção (omissão 0 = V12). Pesos em /128 como corr_pawn_w.
TUNE(corr_more, 0, 0, 1, 1);
// V13: futilidade das capturas más (forma do Sirius: só no estágio das más, corta o resto). Omissão 0 = V12.
TUNE(fut_noisy, 0, 0, 1, 1);
TUNE(fut_noisy_depth, 5, 2, 8, 1);
TUNE(fut_noisy_base, 1, 0, 150, 15);
TUNE(fut_noisy_mult, 110, 50, 200, 10);
TUNE(corr_minor_w, 64, 0, 192, 16);
TUNE(corr_major_w, 64, 0, 192, 16);
TUNE(corr_thr_w, 64, 0, 192, 16);
TUNE(corr_cont_w, 64, 0, 192, 16);        // peso do par k=2; k=3..7 decrescem (48,40,40,32,24 de 64)
// poda antes dos lances
TUNE(rfp_depth, 8, 4, 12, 1);
TUNE(rfp_margin, 80, 40, 140, 6);
TUNE(rfp_impr, 40, 10, 100, 6);
TUNE(razor_depth, 3, 1, 5, 1);
TUNE(razor_margin, 300, 150, 600, 25);
TUNE(nmp_min_depth, 3, 2, 5, 1);
TUNE(nmp_base, 4, 2, 6, 1);
TUNE(nmp_div, 3, 2, 6, 1);
TUNE(nmp_eval_div, 200, 80, 400, 20);
TUNE(nmp_eval_max, 3, 1, 6, 1);
TUNE(nmp_verify_depth, 14, 8, 20, 1);
TUNE(probcut_depth, 5, 3, 8, 1);
TUNE(probcut_margin, 200, 100, 350, 15);
TUNE(iir_depth, 4, 2, 8, 1);
// poda dentro do ciclo
TUNE(lmp_base, 3, 1, 8, 1);
TUNE(prune_pawn_end, 0, 0, 1, 1);      // podar no ciclo também sem peças (finais de peões); o nulo continua a exigir peças
TUNE(fut_depth, 8, 4, 12, 1);
TUNE(fut_base, 100, 40, 200, 10);
TUNE(fut_mult, 90, 40, 160, 8);
TUNE(see_quiet, 30, 10, 80, 4);          // limiar = -see_quiet * lmrDepth^2
TUNE(see_noisy, 90, 40, 160, 8);         // limiar = -see_noisy * depth
TUNE(hist_prune_depth, 4, 2, 8, 1);
TUNE(hist_prune, 3000, 1000, 6000, 250);
// extensões
TUNE(se_depth, 6, 4, 10, 1);
TUNE(se_margin, 10, 4, 32, 2);           // beta singular = ttScore - se_margin*depth/8
TUNE(se_double, 20, 0, 60, 4);
// LMR
TUNE(lmr_base, 75, 0, 150, 10);          // centésimos
TUNE(lmr_div, 230, 150, 350, 10);        // centésimos
TUNE(lmr_hist_div, 8000, 3000, 16000, 500);
// qsearch
TUNE(qs_fut, 100, 0, 250, 15);
// histórias
TUNE(hist_bonus_mult, 300, 100, 500, 20);
TUNE(hist_bonus_off, 150, 0, 400, 25);
TUNE(hist_bonus_max, 2400, 1000, 4000, 100);
TUNE(hist_malus_mult, 300, 100, 500, 20);
TUNE(hist_malus_off, 150, 0, 400, 25);
TUNE(hist_malus_max, 1500, 800, 4000, 100);
}  // namespace P
