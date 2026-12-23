// BOTKILL V9 — tabelas de finais Syzygy através do Fathom (MIT, externo/fathom).
// Raiz: lance óptimo pela distância ao zero (respeita a regra dos 50 lances).
// Procura: ganha/empata/perde quando a contagem dos 50 lances está a zero e não há roques.
#pragma once
#include "position.h"
#include <string>

namespace TB {
bool init(const std::string& path);   // true se carregou alguma tabela
int largest();                        // maior número de peças disponível (0 = nenhuma)
// procura: devolve true e wdl em {-2..2} (perde, perde-salvo-pelos-50, empate, ganha-travada-pelos-50, ganha)
bool probe_wdl(const Position& pos, int& wdl);
// raiz: devolve true, o lance e o wdl
bool probe_root(const Position& pos, Move& m, int& wdl);
}
