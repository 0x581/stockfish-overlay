#include "game_record.h"

#include <cstdlib>
#include <ctime>

namespace co
{

    namespace
    {
        const std::string kStartFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

        char piece_letter(PieceType t)
        {
            switch (t)
            {
            case PieceType::Knight: return 'N';
            case PieceType::Bishop: return 'B';
            case PieceType::Rook: return 'R';
            case PieceType::Queen: return 'Q';
            case PieceType::King: return 'K';
            default: return '\0';
            }
        }

        // Position part of a FEN (board, side, castling, en passant) without the move counters,
        // so a position reached again compares equal whatever the counters say.
        std::string position_key(const Board &b)
        {
            const std::string f = b.fen();
            size_t pos = 0;
            for (int spaces = 0; spaces < 4 && pos != std::string::npos; ++spaces)
                pos = f.find(' ', pos + 1);
            return pos == std::string::npos ? f : f.substr(0, pos);
        }
    } // namespace

    std::string to_san(const Board &pos, const Move &m)
    {
        const Piece p = pos.at(m.from);
        std::string s;

        if (p.type == PieceType::King && std::abs(sq_file(m.to) - sq_file(m.from)) == 2)
        {
            s = sq_file(m.to) > sq_file(m.from) ? "O-O" : "O-O-O";
        }
        else
        {
            const bool capture = !pos.at(m.to).empty() ||
                                 (p.type == PieceType::Pawn && sq_file(m.to) != sq_file(m.from));
            if (p.type == PieceType::Pawn)
            {
                if (capture)
                    s += static_cast<char>('a' + sq_file(m.from));
            }
            else
            {
                s += piece_letter(p.type);
                // Disambiguate against other pieces of the same kind that can reach the same square.
                bool clash = false, same_file = false, same_rank = false;
                for (const Move &o : pos.legal_moves())
                {
                    if (o.to != m.to || o.from == m.from || pos.at(o.from) != p)
                        continue;
                    clash = true;
                    same_file |= sq_file(o.from) == sq_file(m.from);
                    same_rank |= sq_rank(o.from) == sq_rank(m.from);
                }
                if (clash)
                {
                    if (!same_file)
                        s += static_cast<char>('a' + sq_file(m.from));
                    else if (!same_rank)
                        s += static_cast<char>('1' + sq_rank(m.from));
                    else
                        s += sq_to_string(m.from);
                }
            }
            if (capture)
                s += 'x';
            s += sq_to_string(m.to);
            if (m.promotion != PieceType::None)
            {
                s += '=';
                s += piece_letter(m.promotion);
            }
        }

        Board after = pos;
        after.make_move(m, false);
        if (after.is_checkmate())
            s += '#';
        else if (after.is_in_check(after.turn()))
            s += '+';
        return s;
    }

    GameRecord::GameRecord() { reset(Board{}); }

    void GameRecord::reset(const Board &start)
    {
        boards_.assign(1, start);
        fens_.assign(1, position_key(start));
        san_.clear();
    }

    void GameRecord::sync(const Board &now)
    {
        const std::string key = position_key(now);
        if (key == fens_.back())
            return;

        // Take-back: the position was already reached earlier in this game.
        for (size_t i = fens_.size() - 1; i-- > 0;)
        {
            if (fens_[i] == key)
            {
                boards_.resize(i + 1);
                fens_.resize(i + 1);
                san_.resize(i);
                return;
            }
        }

        // One ply, or two plies (move + instant reply) from the last known position.
        const Board last = boards_.back();
        for (const Move &m1 : last.legal_moves())
        {
            Board b1 = last;
            b1.make_move(m1, false);
            if (position_key(b1) == key)
            {
                san_.push_back(to_san(last, m1));
                boards_.push_back(b1);
                fens_.push_back(key);
                return;
            }
        }
        for (const Move &m1 : last.legal_moves())
        {
            Board b1 = last;
            b1.make_move(m1, false);
            for (const Move &m2 : b1.legal_moves())
            {
                Board b2 = b1;
                b2.make_move(m2, false);
                if (position_key(b2) == key)
                {
                    san_.push_back(to_san(last, m1));
                    san_.push_back(to_san(b1, m2));
                    boards_.push_back(b1);
                    boards_.push_back(b2);
                    fens_.push_back(position_key(b1));
                    fens_.push_back(key);
                    return;
                }
            }
        }

        reset(now); // unrelated position (new game, resync)
    }

    std::string GameRecord::movetext() const
    {
        std::string out;
        int number = first_move_number();
        bool black = starts_with_black();
        for (size_t i = 0; i < san_.size(); ++i)
        {
            if (!out.empty())
                out += ' ';
            if (!black)
                out += std::to_string(number) + ". ";
            else if (i == 0)
                out += std::to_string(number) + "... ";
            out += san_[i];
            if (black)
                ++number;
            black = !black;
        }
        return out;
    }

    std::string GameRecord::pgn() const
    {
        char date[16] = "????.??.??";
        const std::time_t t = std::time(nullptr);
        std::tm tm{};
        if (localtime_s(&tm, &t) == 0)
            std::strftime(date, sizeof(date), "%Y.%m.%d", &tm);

        std::string out;
        out += "[Event \"Chess Overlay analysis\"]\n";
        out += "[Site \"Local\"]\n";
        out += std::string("[Date \"") + date + "\"]\n";
        out += "[White \"?\"]\n[Black \"?\"]\n";

        const Board &end = boards_.back();
        const char *result = "*";
        if (end.is_checkmate())
            result = end.turn() == ColorSide::White ? "0-1" : "1-0";
        else if (end.is_stalemate())
            result = "1/2-1/2";
        out += std::string("[Result \"") + result + "\"]\n";

        const std::string start_fen = boards_.front().fen();
        if (start_fen != kStartFen)
            out += "[SetUp \"1\"]\n[FEN \"" + start_fen + "\"]\n";

        out += "\n" + movetext();
        out += (san_.empty() ? "" : " ") + std::string(result) + "\n";
        return out;
    }

} // namespace co
