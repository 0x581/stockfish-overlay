// Move list of the tracked game: follows the tracked Board, turns its changes into SAN moves and
// exports them as PGN. Works only from board snapshots, so it needs no hooks into the tracker.
#pragma once

#include <string>
#include <vector>

#include "chess.h"

namespace co
{

    // Standard algebraic notation of a legal move `m` in `pos` (e.g. "Nbd7", "exd6", "O-O", "e8=Q+").
    std::string to_san(const Board &pos, const Move &m);

    class GameRecord
    {
    public:
        GameRecord();

        // Starts a new record from `start` (normally the initial position).
        void reset(const Board &start);

        // Follows the tracked board: appends the move(s) leading to `now`, cuts the list back when
        // `now` is an earlier position (a take-back), or restarts the record when `now` is unrelated.
        void sync(const Board &now);

        const std::vector<std::string> &san_moves() const { return san_; }
        // Full-move number and side of the first recorded ply (the start may be a mid-game FEN).
        int first_move_number() const { return boards_.front().fullmove_number(); }
        bool starts_with_black() const { return boards_.front().turn() == ColorSide::Black; }

        // Movetext only ("1. e4 e5 2. Nf3"), and a full PGN with headers.
        std::string movetext() const;
        std::string pgn() const;

    private:
        std::vector<Board> boards_; // boards_[i] = position after i plies; boards_[0] = start
        std::vector<std::string> san_;
        std::vector<std::string> fens_;
    };

} // namespace co
