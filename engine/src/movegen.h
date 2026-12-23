#pragma once
#include "position.h"

// NOISY = capturas (incl. promoções com captura e en passant) + promoção a dama calma.
// QUIET = o resto (calmos, sub-promoções calmas, roques). ALL = os dois.
// Em xeque, só se geram lances que podem resolver o xeque (a legalidade final é is_legal).
enum GenType { NOISY, QUIET, ALL };

void generate(const Position& pos, MoveList& list, GenType type);
void generate_legal(Position& pos, MoveList& list);
