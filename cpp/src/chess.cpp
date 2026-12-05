#include "chess.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace co
{

    namespace
    {

        constexpr uint8_t kCastleWK = 1 << 0;
        constexpr uint8_t kCastleWQ = 1 << 1;
        constexpr uint8_t kCastleBK = 1 << 2;
        constexpr uint8_t kCastleBQ = 1 << 3;

        char piece_to_char(Piece p)
        {
            if (p.empty())
                return '.';
            char c = ' ';
            switch (p.type)
            {
            case PieceType::Pawn:
                c = 'P';
                break;
            case PieceType::Knight:
                c = 'N';
                break;
            case PieceType::Bishop:
                c = 'B';
                break;
            case PieceType::Rook:
                c = 'R';
                break;
            case PieceType::Queen:
                c = 'Q';
                break;
            case PieceType::King:
                c = 'K';
                break;
            default:
                break;
            }
            return (p.side == ColorSide::White) ? c : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }

        Piece char_to_piece(char c)
        {
            ColorSide side = std::isupper(static_cast<unsigned char>(c)) ? ColorSide::White : ColorSide::Black;
            switch (static_cast<char>(std::toupper(static_cast<unsigned char>(c))))
            {
            case 'P':
                return {PieceType::Pawn, side};
            case 'N':
                return {PieceType::Knight, side};
            case 'B':
                return {PieceType::Bishop, side};
            case 'R':
                return {PieceType::Rook, side};
            case 'Q':
                return {PieceType::Queen, side};
            case 'K':
                return {PieceType::King, side};
            default:
                return {};
            }
        }

        ColorSide opposite(ColorSide s)
        {
            return (s == ColorSide::White) ? ColorSide::Black : ColorSide::White;
        }

    } // namespace

    std::string sq_to_string(int sq)
    {
        if (sq < 0 || sq >= 64)
            return "-";
        std::string s(2, ' ');
        s[0] = static_cast<char>('a' + sq_file(sq));
        s[1] = static_cast<char>('1' + sq_rank(sq));
        return s;
    }

    int string_to_sq(const std::string &s)
    {
        if (s.size() < 2)
            return -1;
        const int f = s[0] - 'a';
        const int r = s[1] - '1';
        if (f < 0 || f > 7 || r < 0 || r > 7)
            return -1;
        return make_sq(f, r);
    }

    std::string Move::to_uci() const
    {
        if (!valid())
            return "";
        std::string out = sq_to_string(from) + sq_to_string(to);
        switch (promotion)
        {
        case PieceType::Queen:
            out += 'q';
            break;
        case PieceType::Rook:
            out += 'r';
            break;
        case PieceType::Bishop:
            out += 'b';
            break;
        case PieceType::Knight:
            out += 'n';
            break;
        default:
            break;
        }
        return out;
    }

    std::optional<Move> Move::from_uci(const std::string &uci)
    {
        if (uci.size() < 4)
            return std::nullopt;
        Move m;
        m.from = string_to_sq(uci.substr(0, 2));
        m.to = string_to_sq(uci.substr(2, 2));
        if (!m.valid())
            return std::nullopt;
        if (uci.size() >= 5)
        {
            switch (static_cast<char>(std::tolower(static_cast<unsigned char>(uci[4]))))
            {
            case 'q':
                m.promotion = PieceType::Queen;
                break;
            case 'r':
                m.promotion = PieceType::Rook;
                break;
            case 'b':
                m.promotion = PieceType::Bishop;
                break;
            case 'n':
                m.promotion = PieceType::Knight;
                break;
            default:
                return std::nullopt;
            }
        }
        return m;
    }

    Board::Board() { reset(); }

    void Board::reset()
    {
        set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    }

    bool Board::set_fen(const std::string &fen_str)
    {
        std::istringstream iss(fen_str);
        std::string placement, active, castling, ep;
        int half = 0, full = 1;
        if (!(iss >> placement >> active >> castling >> ep))
            return false;
        if (!(iss >> half))
            half = 0;
        if (!(iss >> full))
            full = 1;

        std::array<Piece, 64> next{};
        int rank = 7, file = 0;
        for (char c : placement)
        {
            if (c == '/')
            {
                if (file != 8 || rank <= 0)
                    return false;
                --rank;
                file = 0;
            }
            else if (c >= '1' && c <= '8')
            {
                file += (c - '0');
                if (file > 8)
                    return false;
            }
            else
            {
                Piece p = char_to_piece(c);
                if (p.empty() || file >= 8)
                    return false;
                next[static_cast<size_t>(make_sq(file++, rank))] = p;
            }
        }
        if (rank != 0 || file != 8)
            return false;

        squares_ = next;
        turn_ = (active == "b") ? ColorSide::Black : ColorSide::White;
        castling_ = 0;
        if (castling != "-")
        {
            for (char c : castling)
            {
                if (c == 'K')
                    castling_ |= kCastleWK;
                else if (c == 'Q')
                    castling_ |= kCastleWQ;
                else if (c == 'k')
                    castling_ |= kCastleBK;
                else if (c == 'q')
                    castling_ |= kCastleBQ;
            }
        }
        ep_square_ = (ep == "-") ? -1 : string_to_sq(ep);
        halfmove_ = half;
        fullmove_ = std::max(1, full);
        return true;
    }

    std::string Board::fen() const
    {
        std::ostringstream oss;
        for (int r = 7; r >= 0; --r)
        {
            int empty_run = 0;
            for (int f = 0; f < 8; ++f)
            {
                Piece p = at(f, r);
                if (p.empty())
                {
                    ++empty_run;
                }
                else
                {
                    if (empty_run > 0)
                    {
                        oss << empty_run;
                        empty_run = 0;
                    }
                    oss << piece_to_char(p);
                }
            }
            if (empty_run > 0)
                oss << empty_run;
            if (r > 0)
                oss << '/';
        }
        oss << (turn_ == ColorSide::White ? " w " : " b ");
        if (castling_ == 0)
        {
            oss << '-';
        }
        else
        {
            if (castling_ & kCastleWK)
                oss << 'K';
            if (castling_ & kCastleWQ)
                oss << 'Q';
            if (castling_ & kCastleBK)
                oss << 'k';
            if (castling_ & kCastleBQ)
                oss << 'q';
        }
        oss << ' ' << (ep_square_ >= 0 ? sq_to_string(ep_square_) : "-")
            << ' ' << halfmove_ << ' ' << fullmove_;
        return oss.str();
    }

    bool Board::is_square_attacked(int sq, ColorSide by_side) const
    {
        const int f = sq_file(sq);
        const int r = sq_rank(sq);

        // Pawns
        const int pawn_dir = (by_side == ColorSide::White) ? -1 : 1;
        const int pr = r + pawn_dir;
        if (pr >= 0 && pr < 8)
        {
            for (int df : {-1, 1})
            {
                const int pf = f + df;
                if (pf >= 0 && pf < 8)
                {
                    Piece p = at(pf, pr);
                    if (p.type == PieceType::Pawn && p.side == by_side)
                        return true;
                }
            }
        }

        // Knights
        static constexpr int kKnightD[8][2] = {
            {-2, -1}, {-2, 1}, {-1, -2}, {-1, 2}, {1, -2}, {1, 2}, {2, -1}, {2, 1}};
        for (const auto &d : kKnightD)
        {
            const int nf = f + d[0], nr = r + d[1];
            if (nf >= 0 && nf < 8 && nr >= 0 && nr < 8)
            {
                Piece p = at(nf, nr);
                if (p.type == PieceType::Knight && p.side == by_side)
                    return true;
            }
        }

        // King
        for (int df = -1; df <= 1; ++df)
        {
            for (int dr = -1; dr <= 1; ++dr)
            {
                if (df == 0 && dr == 0)
                    continue;
                const int kf = f + df, kr = r + dr;
                if (kf >= 0 && kf < 8 && kr >= 0 && kr < 8)
                {
                    Piece p = at(kf, kr);
                    if (p.type == PieceType::King && p.side == by_side)
                        return true;
                }
            }
        }

        // Rook / Queen orthogonal rays
        static constexpr int kOrtho[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        for (const auto &d : kOrtho)
        {
            int cf = f + d[0], cr = r + d[1];
            while (cf >= 0 && cf < 8 && cr >= 0 && cr < 8)
            {
                Piece p = at(cf, cr);
                if (!p.empty())
                {
                    if (p.side == by_side && (p.type == PieceType::Rook || p.type == PieceType::Queen))
                        return true;
                    break;
                }
                cf += d[0];
                cr += d[1];
            }
        }

        // Bishop / Queen diagonal rays
        static constexpr int kDiag[4][2] = {{1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
        for (const auto &d : kDiag)
        {
            int cf = f + d[0], cr = r + d[1];
            while (cf >= 0 && cf < 8 && cr >= 0 && cr < 8)
            {
                Piece p = at(cf, cr);
                if (!p.empty())
                {
                    if (p.side == by_side && (p.type == PieceType::Bishop || p.type == PieceType::Queen))
                        return true;
                    break;
                }
                cf += d[0];
                cr += d[1];
            }
        }
        return false;
    }

    bool Board::is_in_check(ColorSide side) const
    {
        for (int sq = 0; sq < 64; ++sq)
        {
            Piece p = at(sq);
            if (p.type == PieceType::King && p.side == side)
                return is_square_attacked(sq, opposite(side));
        }
        return false;
    }

    std::vector<Move> Board::pseudo_legal_moves() const
    {
        std::vector<Move> out;
        out.reserve(48);

        const ColorSide us = turn_;
        const ColorSide them = opposite(us);

        auto add_pawn_move = [&](int from, int to)
        {
            const int tr = sq_rank(to);
            if (tr == 0 || tr == 7)
            {
                out.push_back({from, to, PieceType::Queen});
                out.push_back({from, to, PieceType::Rook});
                out.push_back({from, to, PieceType::Bishop});
                out.push_back({from, to, PieceType::Knight});
            }
            else
            {
                out.push_back({from, to, PieceType::None});
            }
        };

        for (int sq = 0; sq < 64; ++sq)
        {
            Piece p = at(sq);
            if (p.empty() || p.side != us)
                continue;
            const int f = sq_file(sq);
            const int r = sq_rank(sq);

            if (p.type == PieceType::Pawn)
            {
                const int dir = (us == ColorSide::White) ? 1 : -1;
                const int start_rank = (us == ColorSide::White) ? 1 : 6;
                const int nr = r + dir;
                if (nr >= 0 && nr < 8)
                {
                    const int fwd = make_sq(f, nr);
                    if (at(fwd).empty())
                    {
                        add_pawn_move(sq, fwd);
                        if (r == start_rank)
                        {
                            const int fwd2 = make_sq(f, r + 2 * dir);
                            if (at(fwd2).empty())
                                out.push_back({sq, fwd2, PieceType::None});
                        }
                    }
                    for (int df : {-1, 1})
                    {
                        const int nf = f + df;
                        if (nf < 0 || nf > 7)
                            continue;
                        const int cap = make_sq(nf, nr);
                        Piece target = at(cap);
                        if ((!target.empty() && target.side == them) || cap == ep_square_)
                        {
                            add_pawn_move(sq, cap);
                        }
                    }
                }
            }
            else if (p.type == PieceType::Knight)
            {
                static constexpr int kKnightD[8][2] = {
                    {-2, -1}, {-2, 1}, {-1, -2}, {-1, 2}, {1, -2}, {1, 2}, {2, -1}, {2, 1}};
                for (const auto &d : kKnightD)
                {
                    const int nf = f + d[0], nr = r + d[1];
                    if (nf >= 0 && nf < 8 && nr >= 0 && nr < 8)
                    {
                        Piece t = at(nf, nr);
                        if (t.empty() || t.side == them)
                            out.push_back({sq, make_sq(nf, nr)});
                    }
                }
            }
            else if (p.type == PieceType::King)
            {
                for (int df = -1; df <= 1; ++df)
                {
                    for (int dr = -1; dr <= 1; ++dr)
                    {
                        if (df == 0 && dr == 0)
                            continue;
                        const int nf = f + df, nr = r + dr;
                        if (nf >= 0 && nf < 8 && nr >= 0 && nr < 8)
                        {
                            Piece t = at(nf, nr);
                            if (t.empty() || t.side == them)
                                out.push_back({sq, make_sq(nf, nr)});
                        }
                    }
                }
                // Castling
                if (us == ColorSide::White && sq == make_sq(4, 0) && !is_square_attacked(sq, them))
                {
                    if ((castling_ & kCastleWK) && at(5, 0).empty() && at(6, 0).empty() &&
                        !is_square_attacked(make_sq(5, 0), them) && !is_square_attacked(make_sq(6, 0), them))
                    {
                        out.push_back({sq, make_sq(6, 0)});
                    }
                    if ((castling_ & kCastleWQ) && at(3, 0).empty() && at(2, 0).empty() && at(1, 0).empty() &&
                        !is_square_attacked(make_sq(3, 0), them) && !is_square_attacked(make_sq(2, 0), them))
                    {
                        out.push_back({sq, make_sq(2, 0)});
                    }
                }
                else if (us == ColorSide::Black && sq == make_sq(4, 7) && !is_square_attacked(sq, them))
                {
                    if ((castling_ & kCastleBK) && at(5, 7).empty() && at(6, 7).empty() &&
                        !is_square_attacked(make_sq(5, 7), them) && !is_square_attacked(make_sq(6, 7), them))
                    {
                        out.push_back({sq, make_sq(6, 7)});
                    }
                    if ((castling_ & kCastleBQ) && at(3, 7).empty() && at(2, 7).empty() && at(1, 7).empty() &&
                        !is_square_attacked(make_sq(3, 7), them) && !is_square_attacked(make_sq(2, 7), them))
                    {
                        out.push_back({sq, make_sq(2, 7)});
                    }
                }
            }
            else
            {
                // Sliding pieces
                static constexpr int kDirs[8][2] = {
                    {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
                const int start = (p.type == PieceType::Bishop) ? 4 : 0;
                const int end = (p.type == PieceType::Rook) ? 4 : 8;
                for (int i = start; i < end; ++i)
                {
                    int cf = f + kDirs[i][0], cr = r + kDirs[i][1];
                    while (cf >= 0 && cf < 8 && cr >= 0 && cr < 8)
                    {
                        Piece t = at(cf, cr);
                        if (t.empty())
                        {
                            out.push_back({sq, make_sq(cf, cr)});
                        }
                        else
                        {
                            if (t.side == them)
                                out.push_back({sq, make_sq(cf, cr)});
                            break;
                        }
                        cf += kDirs[i][0];
                        cr += kDirs[i][1];
                    }
                }
            }
        }
        return out;
    }

    void Board::apply_unchecked(const Move &m)
    {
        Piece moving = squares_[static_cast<size_t>(m.from)];
        Piece captured = squares_[static_cast<size_t>(m.to)];
        const int ff = sq_file(m.from), fr = sq_rank(m.from);
        const int tf = sq_file(m.to), tr = sq_rank(m.to);

        // En-passant capture
        if (moving.type == PieceType::Pawn && m.to == ep_square_ && captured.empty())
        {
            const int cap_sq = make_sq(tf, fr);
            squares_[static_cast<size_t>(cap_sq)] = {};
        }

        // Castling rook move
        if (moving.type == PieceType::King && std::abs(tf - ff) == 2)
        {
            if (tf == 6)
            {
                squares_[static_cast<size_t>(make_sq(5, fr))] = squares_[static_cast<size_t>(make_sq(7, fr))];
                squares_[static_cast<size_t>(make_sq(7, fr))] = {};
            }
            else if (tf == 2)
            {
                squares_[static_cast<size_t>(make_sq(3, fr))] = squares_[static_cast<size_t>(make_sq(0, fr))];
                squares_[static_cast<size_t>(make_sq(0, fr))] = {};
            }
        }

        squares_[static_cast<size_t>(m.to)] =
            (m.promotion != PieceType::None) ? Piece{m.promotion, moving.side} : moving;
        squares_[static_cast<size_t>(m.from)] = {};

        // Update castling rights
        auto clear_rook_castle = [&](int sq)
        {
            if (sq == make_sq(0, 0))
                castling_ &= ~kCastleWQ;
            else if (sq == make_sq(7, 0))
                castling_ &= ~kCastleWK;
            else if (sq == make_sq(0, 7))
                castling_ &= ~kCastleBQ;
            else if (sq == make_sq(7, 7))
                castling_ &= ~kCastleBK;
        };
        if (moving.type == PieceType::King)
        {
            if (moving.side == ColorSide::White)
                castling_ &= ~(kCastleWK | kCastleWQ);
            else
                castling_ &= ~(kCastleBK | kCastleBQ);
        }
        clear_rook_castle(m.from);
        clear_rook_castle(m.to);

        // Update en-passant square
        if (moving.type == PieceType::Pawn && std::abs(tr - fr) == 2)
        {
            ep_square_ = make_sq(ff, (fr + tr) / 2);
        }
        else
        {
            ep_square_ = -1;
        }

        // Clocks & turn
        if (moving.type == PieceType::Pawn || !captured.empty())
            halfmove_ = 0;
        else
            ++halfmove_;

        if (turn_ == ColorSide::Black)
            ++fullmove_;
        turn_ = opposite(turn_);
    }

    std::vector<Move> Board::legal_moves() const
    {
        std::vector<Move> legal;
        const ColorSide us = turn_;
        for (const Move &m : pseudo_legal_moves())
        {
            Board copy = *this;
            copy.apply_unchecked(m);
            if (!copy.is_in_check(us))
                legal.push_back(m);
        }
        return legal;
    }

    bool Board::make_move(const Move &m, bool verify)
    {
        if (!m.valid())
            return false;
        if (verify)
        {
            const auto legals = legal_moves();
            if (std::find(legals.begin(), legals.end(), m) == legals.end())
                return false;
        }
        apply_unchecked(m);
        return true;
    }

    bool Board::is_checkmate() const
    {
        return is_in_check(turn_) && legal_moves().empty();
    }

    bool Board::is_stalemate() const
    {
        return !is_in_check(turn_) && legal_moves().empty();
    }

    OccupancyGrid Board::occupancy() const
    {
        OccupancyGrid grid{};
        for (int i = 0; i < 64; ++i)
        {
            const Piece p = squares_[static_cast<size_t>(i)];
            if (p.empty())
                grid[static_cast<size_t>(i)] = 0;
            else
                grid[static_cast<size_t>(i)] = (p.side == ColorSide::White) ? 1 : 2;
        }
        return grid;
    }

    std::optional<Move> Board::match_observed_occupancy(const OccupancyGrid &observed, int max_mismatches) const
    {
        const auto legals = legal_moves();
        int best_err = 65;
        int second_err = 65;
        std::optional<Move> best_move;

        for (const Move &m : legals)
        {
            Board next = *this;
            next.apply_unchecked(m);
            const OccupancyGrid expected = next.occupancy();
            int err = 0;
            for (int i = 0; i < 64; ++i)
            {
                if (expected[static_cast<size_t>(i)] != observed[static_cast<size_t>(i)])
                    ++err;
            }
            if (err < best_err)
            {
                second_err = best_err;
                best_err = err;
                best_move = m;
            }
            else if (err < second_err)
            {
                second_err = err;
            }
        }

        if (!best_move || best_err > max_mismatches)
            return std::nullopt;
        // Require unique clear winner (avoid ambiguous pawn promotions unless forced)
        if (second_err == best_err && best_move->promotion == PieceType::None)
            return std::nullopt;
        return best_move;
    }

    std::optional<std::array<Move, 2>> Board::match_observed_two_plies(const OccupancyGrid &observed,
                                                                      int max_mismatches) const
    {
        int best_err = 65;
        int second_err = 65;
        std::optional<std::array<Move, 2>> best;

        for (const Move &m1 : legal_moves())
        {
            // Only promote to a queen in the first ply; under-promotions look identical and only add ties
            if (m1.promotion != PieceType::None && m1.promotion != PieceType::Queen)
                continue;
            Board mid = *this;
            mid.apply_unchecked(m1);
            for (const Move &m2 : mid.legal_moves())
            {
                if (m2.promotion != PieceType::None && m2.promotion != PieceType::Queen)
                    continue;
                Board next = mid;
                next.apply_unchecked(m2);
                const OccupancyGrid expected = next.occupancy();
                int err = 0;
                for (int i = 0; i < 64 && err <= second_err; ++i)
                {
                    if (expected[static_cast<size_t>(i)] != observed[static_cast<size_t>(i)])
                        ++err;
                }
                if (err < best_err)
                {
                    second_err = best_err;
                    best_err = err;
                    best = std::array<Move, 2>{m1, m2};
                }
                else if (err < second_err)
                {
                    second_err = err;
                }
            }
        }

        if (!best || best_err > max_mismatches || second_err == best_err)
            return std::nullopt;
        return best;
    }

} // namespace co