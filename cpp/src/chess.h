// Complete legal chess state, move generator, FEN serializer, and occupancy matching
// (C++ replacement for python-chess + tracker state logic).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace co
{

    enum class ColorSide : uint8_t
    {
        White = 0,
        Black = 1
    };

    enum class PieceType : uint8_t
    {
        None = 0,
        Pawn = 1,
        Knight = 2,
        Bishop = 3,
        Rook = 4,
        Queen = 5,
        King = 6
    };

    struct Piece
    {
        PieceType type = PieceType::None;
        ColorSide side = ColorSide::White;

        bool empty() const { return type == PieceType::None; }
        bool operator==(const Piece &) const = default;
    };

    // Square index 0..63: sq = rank * 8 + file (rank 0 = rank 1 / White home, file 0 = 'a')
    struct Move
    {
        int from = -1;
        int to = -1;
        PieceType promotion = PieceType::None;

        bool valid() const { return from >= 0 && from < 64 && to >= 0 && to < 64; }
        bool operator==(const Move &) const = default;

        std::string to_uci() const;
        static std::optional<Move> from_uci(const std::string &uci);
    };

    // 64-entry occupancy state used by vision/tracking to match frames against legal moves
    // 0 = empty, 1 = White piece, 2 = Black piece
    using OccupancyGrid = std::array<uint8_t, 64>;

    class Board
    {
    public:
        Board();

        void reset();
        bool set_fen(const std::string &fen);
        std::string fen() const;

        Piece at(int sq) const { return squares_[static_cast<size_t>(sq)]; }
        Piece at(int file, int rank) const { return squares_[static_cast<size_t>(rank * 8 + file)]; }

        ColorSide turn() const { return turn_; }
        int fullmove_number() const { return fullmove_; }
        int halfmove_clock() const { return halfmove_; }

        // Generates all strictly legal moves in the current position
        std::vector<Move> legal_moves() const;

        // Applies a move (assumes legal or checks legality if verify == true)
        bool make_move(const Move &m, bool verify = true);

        bool is_in_check(ColorSide side) const;
        bool is_checkmate() const;
        bool is_stalemate() const;

        // Produces the 64-square occupancy signature for visual frame matching
        OccupancyGrid occupancy() const;

        // Finds the legal move whose resulting board occupancy best matches `observed`
        // (returns std::nullopt if ambiguous or score below threshold).
        std::optional<Move> match_observed_occupancy(const OccupancyGrid &observed, int max_mismatches = 2) const;

        // Same over two plies (a move and the reply), for when both happened between two captured
        // frames. Returns the unique best pair, or std::nullopt if none fits or it is ambiguous.
        std::optional<std::array<Move, 2>> match_observed_two_plies(const OccupancyGrid &observed,
                                                                    int max_mismatches = 1) const;

    private:
        std::array<Piece, 64> squares_{};
        ColorSide turn_ = ColorSide::White;
        uint8_t castling_ = 0; // bit 0: K, bit 1: Q, bit 2: k, bit 3: q
        int ep_square_ = -1;   // target square behind double-pushed pawn, or -1
        int halfmove_ = 0;
        int fullmove_ = 1;

        void apply_unchecked(const Move &m);
        bool is_square_attacked(int sq, ColorSide by_side) const;
        std::vector<Move> pseudo_legal_moves() const;
    };

    inline int make_sq(int file, int rank) { return rank * 8 + file; }
    inline int sq_file(int sq) { return sq & 7; }
    inline int sq_rank(int sq) { return sq >> 3; }
    std::string sq_to_string(int sq);
    int string_to_sq(const std::string &s);

} // namespace co