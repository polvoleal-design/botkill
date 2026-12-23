// BOTKILL V9 — tipos de base.
// Casas: a1 = 0, h1 = 7, a8 = 56, h8 = 63. Peça = cor * 6 + tipo.
#pragma once
#include <cstdint>
#include <cstddef>

using u64 = uint64_t;
using u32 = uint32_t;
using u16 = uint16_t;
using u8  = uint8_t;
using i16 = int16_t;
using i32 = int32_t;
using i64 = int64_t;

enum Color : int { WHITE = 0, BLACK = 1 };
enum PieceType : int { PAWN = 0, KNIGHT, BISHOP, ROOK, QUEEN, KING, NO_PIECE_TYPE };
enum Piece : int {
    W_PAWN = 0, W_KNIGHT, W_BISHOP, W_ROOK, W_QUEEN, W_KING,
    B_PAWN, B_KNIGHT, B_BISHOP, B_ROOK, B_QUEEN, B_KING,
    NO_PIECE = 12
};

constexpr Color operator~(Color c) { return Color(c ^ 1); }
constexpr Piece make_piece(Color c, PieceType pt) { return Piece(c * 6 + pt); }
constexpr Color color_of(Piece p) { return Color(p >= 6); }
constexpr PieceType type_of(Piece p) { return PieceType(p % 6); }

constexpr int file_of(int sq) { return sq & 7; }
constexpr int rank_of(int sq) { return sq >> 3; }
constexpr int make_sq(int file, int rank) { return rank * 8 + file; }
constexpr int relative_rank(Color c, int sq) { return c == WHITE ? rank_of(sq) : 7 - rank_of(sq); }
constexpr int flip_sq(int sq) { return sq ^ 56; }

// Direitos de roque: bits 1 = K, 2 = Q, 4 = k, 8 = q.
enum Castling : int { WK = 1, WQ = 2, BK = 4, BQ = 8 };

// Lance em 16 bits: origem (6) | destino (6) << 6 | tipo (4) << 12.
enum MoveFlag : int {
    MF_QUIET = 0, MF_DOUBLE = 1, MF_KCASTLE = 2, MF_QCASTLE = 3, MF_CAPTURE = 4, MF_EP = 5,
    MF_PN = 8, MF_PB = 9, MF_PR = 10, MF_PQ = 11,         // promoções calmas
    MF_PNC = 12, MF_PBC = 13, MF_PRC = 14, MF_PQC = 15     // promoções com captura
};

struct Move {
    u16 v = 0;
    constexpr Move() = default;
    constexpr explicit Move(u16 x) : v(x) {}
    constexpr Move(int from, int to, int flag) : v(u16(from | (to << 6) | (flag << 12))) {}
    constexpr int from() const { return v & 63; }
    constexpr int to() const { return (v >> 6) & 63; }
    constexpr int flag() const { return v >> 12; }
    constexpr bool is_capture() const { return (flag() & MF_CAPTURE) != 0; }
    constexpr bool is_promo() const { return (flag() & 8) != 0; }
    constexpr bool is_castle() const { return flag() == MF_KCASTLE || flag() == MF_QCASTLE; }
    constexpr bool is_ep() const { return flag() == MF_EP; }
    constexpr PieceType promo_type() const { return PieceType(KNIGHT + (flag() & 3)); }
    constexpr bool is_null() const { return v == 0; }
    constexpr bool operator==(Move o) const { return v == o.v; }
    constexpr bool operator!=(Move o) const { return v != o.v; }
};

constexpr int MAX_MOVES = 256;
constexpr int MAX_PLY = 246;

struct MoveList {
    // Sem zerar as 256 entradas (512 bytes) a cada construção: só as n primeiras são lidas.
    union { Move m[MAX_MOVES]; };
    int n = 0;
    MoveList() {}
    void add(Move x) { m[n++] = x; }
    Move* begin() { return m; }
    Move* end() { return m + n; }
    int size() const { return n; }
};
