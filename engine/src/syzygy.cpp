#include "syzygy.h"
#include "movegen.h"
extern "C" {
#include "../externo/fathom/tbprobe.h"
}

namespace TB {
static bool ready = false;

bool init(const std::string& path) {
    ready = !path.empty() && path != "<vazio>" && tb_init(path.c_str()) && TB_LARGEST > 0;
    return ready;
}
int largest() { return ready ? int(TB_LARGEST) : 0; }

static bool eligible(const Position& pos) {
    return ready && pos.state().castling == 0 && popcount(pos.pieces()) <= int(TB_LARGEST);
}

bool probe_wdl(const Position& pos, int& wdl) {
    if (!eligible(pos) || pos.state().rule50 != 0) return false;
    const StateInfo& s = pos.state();
    unsigned r = tb_probe_wdl(pos.pieces(WHITE), pos.pieces(BLACK), pos.pieces(KING), pos.pieces(QUEEN), pos.pieces(ROOK),
                              pos.pieces(BISHOP), pos.pieces(KNIGHT), pos.pieces(PAWN), 0, 0,
                              s.ep >= 0 ? unsigned(s.ep) : 0, pos.side_to_move() == WHITE);
    if (r == TB_RESULT_FAILED) return false;
    wdl = int(r) - 2;   // TB_LOSS=0 .. TB_WIN=4
    return true;
}

bool probe_root(const Position& pos, Move& m, int& wdl) {
    if (!eligible(pos)) return false;
    const StateInfo& s = pos.state();
    unsigned r = tb_probe_root(pos.pieces(WHITE), pos.pieces(BLACK), pos.pieces(KING), pos.pieces(QUEEN), pos.pieces(ROOK),
                               pos.pieces(BISHOP), pos.pieces(KNIGHT), pos.pieces(PAWN), unsigned(s.rule50), 0,
                               s.ep >= 0 ? unsigned(s.ep) : 0, pos.side_to_move() == WHITE, nullptr);
    if (r == TB_RESULT_FAILED || r == TB_RESULT_CHECKMATE || r == TB_RESULT_STALEMATE) return false;
    int from = int(TB_GET_FROM(r)), to = int(TB_GET_TO(r)), pr = int(TB_GET_PROMOTES(r));
    static const PieceType PROMO[5] = {NO_PIECE_TYPE, QUEEN, ROOK, BISHOP, KNIGHT};
    MoveList l;
    Position tmp = pos;
    generate_legal(tmp, l);
    for (Move x : l)
        if (x.from() == from && x.to() == to && (!x.is_promo() ? pr == 0 : x.promo_type() == PROMO[pr])) {
            m = x; wdl = int(TB_GET_WDL(r)) - 2;
            return true;
        }
    return false;
}
}  // namespace TB
