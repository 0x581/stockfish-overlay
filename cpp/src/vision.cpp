#include "vision.h"

#include <algorithm>
#include <utility>
#include <cmath>
#include <numeric>

namespace co
{

    namespace
    {

        inline float color_dist(RGBColor a, RGBColor b)
        {
            const float dr = a.r - b.r;
            const float dg = a.g - b.g;
            const float db = a.b - b.b;
            return std::sqrt(dr * dr + dg * dg + db * db);
        }

        inline float luma(RGBColor c)
        {
            return 0.299f * c.r + 0.587f * c.g + 0.114f * c.b;
        }

        inline RGBColor get_pixel(const Frame &f, int x, int y)
        {
            x = std::clamp(x, 0, f.width - 1);
            y = std::clamp(y, 0, f.height - 1);
            const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(f.stride) + static_cast<size_t>(x) * 4;
            return {
                static_cast<float>(f.bgra[idx + 2]),
                static_cast<float>(f.bgra[idx + 1]),
                static_cast<float>(f.bgra[idx + 0]),
            };
        }

        // Converts chess square (0..63) to grid column/row in [0..7] from top-left of screen
        void sq_to_screen_grid(int sq, bool flipped, int &col, int &row)
        {
            const int f = sq_file(sq);
            const int r = sq_rank(sq);
            if (!flipped)
            {
                col = f;
                row = 7 - r;
            }
            else
            {
                col = 7 - f;
                row = r;
            }
        }

    } // namespace

    // ---------------------------------------------------------------------------------------------
    // BoardGeometry
    // ---------------------------------------------------------------------------------------------

    PointF BoardGeometry::uv_to_px(float u, float v) const
    {
        // Bilinear interpolation across [0]=TL, [1]=TR, [2]=BR, [3]=BL
        const float top_x = corners[0].x + (corners[1].x - corners[0].x) * u;
        const float top_y = corners[0].y + (corners[1].y - corners[0].y) * u;
        const float bot_x = corners[3].x + (corners[2].x - corners[3].x) * u;
        const float bot_y = corners[3].y + (corners[2].y - corners[3].y) * u;
        return {
            top_x + (bot_x - top_x) * v,
            top_y + (bot_y - top_y) * v,
        };
    }

    PointF BoardGeometry::square_center(int sq, bool flipped) const
    {
        int col = 0, row = 0;
        sq_to_screen_grid(sq, flipped, col, row);
        return uv_to_px((col + 0.5f) / 8.0f, (row + 0.5f) / 8.0f);
    }

    std::vector<PointF> BoardGeometry::square_quad(int sq, bool flipped) const
    {
        int col = 0, row = 0;
        sq_to_screen_grid(sq, flipped, col, row);
        const float u0 = col / 8.0f, u1 = (col + 1) / 8.0f;
        const float v0 = row / 8.0f, v1 = (row + 1) / 8.0f;
        return {
            uv_to_px(u0, v0),
            uv_to_px(u1, v0),
            uv_to_px(u1, v1),
            uv_to_px(u0, v1),
        };
    }

    void BoardGeometry::bounds(float &min_x, float &min_y, float &max_x, float &max_y) const
    {
        min_x = max_x = corners[0].x;
        min_y = max_y = corners[0].y;
        for (int i = 1; i < 4; ++i)
        {
            min_x = std::min(min_x, corners[i].x);
            max_x = std::max(max_x, corners[i].x);
            min_y = std::min(min_y, corners[i].y);
            max_y = std::max(max_y, corners[i].y);
        }
    }

    // ---------------------------------------------------------------------------------------------
    // BoardTracker
    // ---------------------------------------------------------------------------------------------

    BoardTracker::BoardTracker() = default;

    void BoardTracker::reset_game()
    {
        candidate_.reset();
        candidate_streak_ = 0;
        history_.clear();
        clear_stuck();
        calibrated_ = false;
    }

    void BoardTracker::clear_calibration()
    {
        geom_.valid = false;
        geom_from_auto_ = false;
        calibrated_ = false;
        calib_issue_.clear();
        calib_failing_ = false;
        next_detect_frame_ = 0;
        candidate_.reset();
        candidate_streak_ = 0;
        history_.clear();
        clear_stuck();
    }

    void BoardTracker::set_manual_corners(const std::array<PointF, 4> &corners)
    {
        geom_.corners = corners;
        geom_.valid = true;
        geom_from_auto_ = false;
        calibrated_ = false;
        calib_issue_.clear();
        calib_failing_ = false;
        candidate_.reset();
        candidate_streak_ = 0;
        history_.clear();
        clear_stuck();
    }

    namespace
    {

        // Widens an edge profile by +-1 px so a line still registers when the true edge sits
        // one pixel off the sampled position (sub-pixel square sizes, anti-aliasing).
        std::vector<float> widen_profile(const std::vector<float> &e)
        {
            const size_t n = e.size();
            std::vector<float> out(n, 0.0f);
            for (size_t i = 0; i < n; ++i)
            {
                float v = e[i];
                if (i > 0)
                    v = std::max(v, e[i - 1]);
                if (i + 1 < n)
                    v = std::max(v, e[i + 1]);
                out[i] = v;
            }
            return out;
        }

        struct AxisFit
        {
            float score = -1e30f;
            float origin = -1.0f;
        };

        // Best placement of 9 equally spaced grid lines (spacing `sq`) along one axis.
        // Energy on the lines counts positive, energy at the square midpoints counts negative:
        // that rejects textured areas and half/double square-size aliases.
        AxisFit fit_axis(const std::vector<float> &resp, float sq, float from, float to, float step)
        {
            AxisFit best;
            const float limit = static_cast<float>(resp.size()) - 1.0f;
            for (float o = std::max(0.0f, from); o <= to; o += step)
            {
                if (o + 8.0f * sq >= limit)
                    break;
                float on = 0.0f, off = 0.0f;
                for (int k = 0; k <= 8; ++k)
                    on += resp[static_cast<size_t>(std::lround(o + k * sq))];
                for (int k = 0; k < 8; ++k)
                    off += resp[static_cast<size_t>(std::lround(o + (k + 0.5f) * sq))];
                const float s = on - off * (9.0f / 8.0f);
                if (s > best.score)
                {
                    best.score = s;
                    best.origin = o;
                }
            }
            return best;
        }

        // Checkerboard strength of an 8x8 grid: luma sampled near the square corners (where pieces
        // rarely reach), correlated with the alternating light/dark pattern. Roughly half the
        // light/dark luma difference for a real board, ~0 for anything else.
        float checker_contrast(const Frame &f, float x0, float y0, float sq)
        {
            static constexpr float kOff[4][2] = {{0.12f, 0.12f}, {0.88f, 0.12f}, {0.12f, 0.88f}, {0.88f, 0.88f}};
            float l[8][8];
            float mean = 0.0f;
            for (int r = 0; r < 8; ++r)
            {
                for (int c = 0; c < 8; ++c)
                {
                    float s = 0.0f;
                    for (const auto &o : kOff)
                    {
                        s += luma(get_pixel(f, static_cast<int>(x0 + (c + o[0]) * sq),
                                            static_cast<int>(y0 + (r + o[1]) * sq)));
                    }
                    l[r][c] = s * 0.25f;
                    mean += l[r][c];
                }
            }
            mean /= 64.0f;
            float corr = 0.0f;
            for (int r = 0; r < 8; ++r)
                for (int c = 0; c < 8; ++c)
                    corr += ((r + c) % 2 == 0 ? 1.0f : -1.0f) * (l[r][c] - mean);
            return std::abs(corr) / 64.0f;
        }

    } // namespace

    bool BoardTracker::auto_detect_board(const Frame &frame)
    {
        if (frame.width < 200 || frame.height < 200 || frame.bgra.empty())
            return false;

        const int W = frame.width;
        const int H = frame.height;
        const uint8_t *px = frame.bgra.data();
        const size_t stride = static_cast<size_t>(frame.stride);

        auto diff3 = [](const uint8_t *a, const uint8_t *b) {
            return static_cast<float>(std::abs(int(a[0]) - int(b[0])) + std::abs(int(a[1]) - int(b[1])) +
                                      std::abs(int(a[2]) - int(b[2])));
        };

        // Full-resolution edge profiles along each axis (the other axis is sampled every 2nd pixel).
        // col_energy[x]: horizontal colour jump between x-1 and x, summed over rows.
        std::vector<float> col_energy(static_cast<size_t>(W), 0.0f);
        std::vector<float> row_energy(static_cast<size_t>(H), 0.0f);
        for (int y = 1; y < H; ++y)
        {
            const uint8_t *cur = px + static_cast<size_t>(y) * stride;
            const uint8_t *prv = cur - stride;
            float row_sum = 0.0f;
            for (int x = 0; x < W; x += 2)
                row_sum += diff3(cur + x * 4, prv + x * 4);
            row_energy[static_cast<size_t>(y)] = row_sum;

            if (y % 2 == 0)
            {
                for (int x = 1; x < W; ++x)
                    col_energy[static_cast<size_t>(x)] += diff3(cur + x * 4, cur + (x - 1) * 4);
            }
        }
        const std::vector<float> col_resp = widen_profile(col_energy);
        const std::vector<float> row_resp = widen_profile(row_energy);

        // Board must cover at least ~1/3 of the shorter frame side.
        const float min_sq = static_cast<float>(std::max(16, std::min(W, H) / 24));
        const float max_sq = static_cast<float>(std::min(W, H) - 2) / 8.0f;
        constexpr float kMinChecker = 12.0f;

        // Coarse pass: half-pixel square sizes, 1 px offsets.
        float best_score = 0.0f;
        float best_sq = 0.0f, best_x0 = -1.0f, best_y0 = -1.0f;
        for (float sq = min_sq; sq <= max_sq; sq += 0.5f)
        {
            const AxisFit fx = fit_axis(col_resp, sq, 0.0f, static_cast<float>(W), 1.0f);
            const AxisFit fy = fit_axis(row_resp, sq, 0.0f, static_cast<float>(H), 1.0f);
            if (fx.origin < 0.0f || fy.origin < 0.0f)
                continue;
            const float score = fx.score + fy.score;
            if (score <= best_score)
                continue;
            if (checker_contrast(frame, fx.origin, fy.origin, sq) < kMinChecker)
                continue;
            best_score = score;
            best_sq = sq;
            best_x0 = fx.origin;
            best_y0 = fy.origin;
        }
        if (best_sq <= 0.0f)
            return false;

        // Fine pass: sub-pixel square size and offset around the coarse hit.
        float fine_score = -1e30f;
        float sq_f = best_sq, x0_f = best_x0, y0_f = best_y0;
        for (float sq = best_sq - 0.5f; sq <= best_sq + 0.5f; sq += 0.05f)
        {
            const AxisFit fx = fit_axis(col_resp, sq, best_x0 - 3.0f, best_x0 + 3.0f, 0.25f);
            const AxisFit fy = fit_axis(row_resp, sq, best_y0 - 3.0f, best_y0 + 3.0f, 0.25f);
            if (fx.origin < 0.0f || fy.origin < 0.0f)
                continue;
            if (fx.score + fy.score > fine_score)
            {
                fine_score = fx.score + fy.score;
                sq_f = sq;
                x0_f = fx.origin;
                y0_f = fy.origin;
            }
        }

        const float sz = sq_f * 8.0f;
        geom_.corners = {
            PointF{x0_f, y0_f},
            PointF{x0_f + sz, y0_f},
            PointF{x0_f + sz, y0_f + sz},
            PointF{x0_f, y0_f + sz},
        };
        geom_.valid = true;
        return true;
    }

    RGBColor BoardTracker::sample_square_border(const Frame &frame, int sq, bool flipped) const
    {
        int col = 0, row = 0;
        sq_to_screen_grid(sq, flipped, col, row);
        // The square's own background, sampled right inside its four corners (piece sprites
        // rarely reach there). Taking it per square includes last-move / check highlight tints.
        // Median of the 4 samples (mean of the middle two by luma) ignores a coordinate label
        // or a piece base that covers one corner.
        static constexpr float kOff[4][2] = {{0.07f, 0.07f}, {0.93f, 0.07f}, {0.07f, 0.93f}, {0.93f, 0.93f}};
        RGBColor c[4];
        for (int i = 0; i < 4; ++i)
        {
            const PointF p = geom_.uv_to_px((col + kOff[i][0]) / 8.0f, (row + kOff[i][1]) / 8.0f);
            c[i] = get_pixel(frame, static_cast<int>(p.x), static_cast<int>(p.y));
        }
        std::sort(std::begin(c), std::end(c), [](RGBColor a, RGBColor b) { return luma(a) < luma(b); });
        return {(c[1].r + c[2].r) * 0.5f, (c[1].g + c[2].g) * 0.5f, (c[1].b + c[2].b) * 0.5f};
    }

    RGBColor BoardTracker::sample_square_center(const Frame &frame, int sq, bool flipped, float &out_variance) const
    {
        int col = 0, row = 0;
        sq_to_screen_grid(sq, flipped, col, row);
        // 5x5 grid inside the central 44% of the square where pieces sit
        RGBColor samples[25];
        RGBColor sum{};
        int n = 0;
        for (int iy = 0; iy < 5; ++iy)
        {
            for (int ix = 0; ix < 5; ++ix)
            {
                const float u = (col + 0.28f + ix * 0.11f) / 8.0f;
                const float v = (row + 0.28f + iy * 0.11f) / 8.0f;
                const PointF p = geom_.uv_to_px(u, v);
                const RGBColor c = get_pixel(frame, static_cast<int>(p.x), static_cast<int>(p.y));
                samples[n++] = c;
                sum.r += c.r;
                sum.g += c.g;
                sum.b += c.b;
            }
        }
        const RGBColor mean{sum.r / n, sum.g / n, sum.b / n};
        float var = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float d = color_dist(samples[i], mean);
            var += d * d;
        }
        out_variance = std::sqrt(var / n);
        return mean;
    }

    BoardTracker::SquareLook BoardTracker::inspect_square(const Frame &frame, int sq, bool flipped) const
    {
        int col = 0, row = 0;
        sq_to_screen_grid(sq, flipped, col, row);
        const RGBColor bg = sample_square_border(frame, sq, flipped);

        // 7x7 grid over the central 60% of the square. Pixels that differ from the square's own
        // background are piece pixels; their *median* luma gives the piece colour. (The single most
        // different pixel is useless for that: on a light square it is the dark outline of a white piece.)
        float fg_luma[49];
        int hits = 0;
        for (int iy = 0; iy < 7; ++iy)
        {
            for (int ix = 0; ix < 7; ++ix)
            {
                const PointF p = geom_.uv_to_px((col + 0.20f + ix * 0.10f) / 8.0f,
                                                (row + 0.20f + iy * 0.10f) / 8.0f);
                const RGBColor c = get_pixel(frame, static_cast<int>(p.x), static_cast<int>(p.y));
                if (color_dist(c, bg) > 34.0f)
                    fg_luma[hits++] = luma(c);
            }
        }
        SquareLook look;
        look.hits = hits;
        if (hits > 0)
        {
            std::sort(fg_luma, fg_luma + hits);
            look.piece_luma = fg_luma[hits / 2];
            look.luma_lo = fg_luma[hits / 4];
            look.luma_hi = fg_luma[(hits * 3) / 4];
        }
        return look;
    }

    uint8_t BoardTracker::classify_colour(const SquareLook &look) const
    {
        if (colour_refs_.empty())
        {
            const float mid_luma = 0.5f * (white_luma_ + black_luma_);
            return ((look.piece_luma >= mid_luma) == (white_luma_ >= black_luma_)) ? 1 : 2;
        }
        // Vote of the 3 nearest reference pieces (brightness distribution: 25/50/75 % luma).
        float best[3] = {1e30f, 1e30f, 1e30f};
        uint8_t col[3] = {0, 0, 0};
        for (const ColourRef &r : colour_refs_)
        {
            const float d0 = look.luma_lo - r.lo, d1 = look.piece_luma - r.mid, d2 = look.luma_hi - r.hi;
            const float d = d0 * d0 + d1 * d1 + d2 * d2;
            for (int i = 0; i < 3; ++i)
            {
                if (d < best[i])
                {
                    for (int j = 2; j > i; --j)
                    {
                        best[j] = best[j - 1];
                        col[j] = col[j - 1];
                    }
                    best[i] = d;
                    col[i] = r.colour;
                    break;
                }
            }
        }
        // Closer references weigh more: a moved bishop is decided by the bishops seen at calibration
        // even if only two of them exist.
        float white = 0.0f, black = 0.0f;
        for (int i = 0; i < 3; ++i)
        {
            if (col[i] == 0)
                continue;
            const float w = 1.0f / (best[i] + 1.0f);
            (col[i] == 1 ? white : black) += w;
        }
        return white >= black ? 1 : 2;
    }

    bool BoardTracker::calibrate_from_start_position(const Frame &frame, bool &flipped)
    {
        if (!geom_.valid || frame.bgra.empty())
            return false;

        // Ranks 3..6 (0-indexed 2..5) are empty in the starting position
        RGBColor light_sum{}, dark_sum{};
        int light_n = 0, dark_n = 0;
        for (int r = 2; r <= 5; ++r)
        {
            for (int f = 0; f < 8; ++f)
            {
                const int sq = make_sq(f, r);
                float var = 0.0f;
                const RGBColor c = sample_square_center(frame, sq, flipped, var);
                RGBColor &sum = ((f + r) % 2 == 1) ? light_sum : dark_sum;
                int &n = ((f + r) % 2 == 1) ? light_n : dark_n;
                sum.r += c.r;
                sum.g += c.g;
                sum.b += c.b;
                ++n;
                if (inspect_square(frame, sq, flipped).hits >= kMinPieceHits)
                {
                    // not the starting position (or the grid is misplaced)
                    calib_issue_ = "Square " + sq_to_string(sq) + " should be empty (show the starting position / check the grid)";
                    return false;
                }
            }
        }
        light_empty_ = {light_sum.r / light_n, light_sum.g / light_n, light_sum.b / light_n};
        dark_empty_ = {dark_sum.r / dark_n, dark_sum.g / dark_n, dark_sum.b / dark_n};

        // Require distinct light/dark square colors (sanity check that board is actually visible)
        if (color_dist(light_empty_, dark_empty_) < 20.0f)
        {
            calib_issue_ = "Light and dark squares look the same (is the grid in the wrong place?)";
            return false;
        }

        // Piece luminance of White (ranks 1..2) and Black (ranks 7..8); every one of these squares must be occupied
        float w_sum = 0.0f, b_sum = 0.0f;
        int min_hits = 49;
        std::vector<ColourRef> refs;
        for (int f = 0; f < 8; ++f)
        {
            for (int r : {0, 1, 6, 7})
            {
                const SquareLook look = inspect_square(frame, make_sq(f, r), flipped);
                if (look.hits < kMinPieceHits)
                {
                    calib_issue_ = "No piece found on " + sq_to_string(make_sq(f, r)) +
                                   " (show the starting position / check the grid)";
                    return false;
                }
                (r <= 1 ? w_sum : b_sum) += look.piece_luma;
                min_hits = std::min(min_hits, look.hits);
                refs.push_back({look.luma_lo, look.piece_luma, look.luma_hi, static_cast<uint8_t>(r <= 1 ? 1 : 2)});
            }
        }
        white_luma_ = w_sum / 16.0f;
        black_luma_ = b_sum / 16.0f;

        // A square only counts as occupied if it is covered about as much as the smallest real piece
        // (a pawn). Site markers - e.g. Lichess's move-destination dots that appear on every legal
        // target square while a piece is selected - cover far less and would otherwise look like pieces.
        piece_hit_threshold_ = std::max(kMinPieceHits, (min_hits * 3) / 5);

        // White and Black pieces must be told apart by brightness
        if (std::abs(white_luma_ - black_luma_) < 25.0f)
        {
            calib_issue_ = "White and Black pieces cannot be told apart";
            return false;
        }

        // Auto orientation: White's pieces are the brighter ones. If the pieces assumed to be White
        // (ranks 1-2 under the current orientation) are darker, the board is the other way round.
        // A 180° turn maps the start position onto itself (same squares occupied/empty, same
        // light/dark parity), so only the piece colours swap and nothing has to be sampled again.
        if (auto_orient_ && white_luma_ < black_luma_)
        {
            std::swap(white_luma_, black_luma_);
            for (ColourRef &ref : refs)
                ref.colour = ref.colour == 1 ? 2 : 1;
            flipped = !flipped;
        }

        colour_refs_ = std::move(refs);

        // Self-check: classify each reference piece by the other 31 (leave-one-out).
        int loo_errors = 0;
        {
            const std::vector<ColourRef> all = colour_refs_;
            for (size_t i = 0; i < all.size(); ++i)
            {
                colour_refs_ = all;
                colour_refs_.erase(colour_refs_.begin() + static_cast<std::ptrdiff_t>(i));
                SquareLook l;
                l.luma_lo = all[i].lo;
                l.piece_luma = all[i].mid;
                l.luma_hi = all[i].hi;
                loo_errors += classify_colour(l) != all[i].colour;
            }
            colour_refs_ = all;
        }

        calib_issue_.clear();
        calibrated_ = true;
        log(std::string("calibrated: ") + (flipped ? "Black" : "White") + " at the bottom, piece hits >= " + std::to_string(piece_hit_threshold_) + ", colour self-check errors " + std::to_string(loo_errors) + "/32, piece luma white " +
            std::to_string(static_cast<int>(white_luma_)) + " / black " + std::to_string(static_cast<int>(black_luma_)));
        return true;
    }

    std::optional<OccupancyGrid> BoardTracker::observe_occupancy(const Frame &frame, bool flipped) const
    {
        if (!geom_.valid || !calibrated_ || frame.bgra.empty())
            return std::nullopt;

        OccupancyGrid grid{};
        for (int sq = 0; sq < 64; ++sq)
        {
            const SquareLook look = inspect_square(frame, sq, flipped);
            if (look.hits < piece_hit_threshold_)
            {
                grid[static_cast<size_t>(sq)] = 0; // Empty
            }
            else
            {
                grid[static_cast<size_t>(sq)] = classify_colour(look);
            }
        }
        return grid;
    }

    namespace
    {
        int occupancy_error(const OccupancyGrid &a, const OccupancyGrid &b)
        {
            int err = 0;
            for (size_t i = 0; i < a.size(); ++i)
                err += a[i] != b[i];
            return err;
        }

        struct Explanation
        {
            std::vector<Move> moves; // empty: the picture equals `from` itself
            int err = 65;            // squares that still differ afterwards
        };

        // Legal move(s) leading from `from` to the observed occupancy, preferring in this order:
        // no move at all, an exact single move, a move plus the reply (both played between two
        // captured frames, e.g. a bot answering instantly), a single move with up to 2 noisy squares.
        std::optional<Explanation> explain_observation(const Board &from, const OccupancyGrid &obs)
        {
            if (from.occupancy() == obs)
                return Explanation{{}, 0};
            const auto one = from.match_observed_occupancy(obs, 2);
            int one_err = 65;
            if (one)
            {
                Board next = from;
                next.make_move(*one, false);
                one_err = occupancy_error(next.occupancy(), obs);
            }
            if (one && one_err == 0)
                return Explanation{{*one}, 0};
            if (const auto two = from.match_observed_two_plies(obs, 1))
            {
                Board next = from;
                next.make_move((*two)[0], false);
                next.make_move((*two)[1], false);
                return Explanation{{(*two)[0], (*two)[1]}, occupancy_error(next.occupancy(), obs)};
            }
            if (one)
                return Explanation{{*one}, one_err};
            return std::nullopt;
        }
    } // namespace

    bool BoardTracker::process_frame(const Frame &frame, Board &board, bool &flipped, bool auto_detect,
                                     std::chrono::steady_clock::time_point now)
    {
        if (!geom_.valid && auto_detect)
        {
            // Full-frame search is a few ms: retry roughly 6x per second, not on every frame.
            if (frame.id < next_detect_frame_)
                return false;
            next_detect_frame_ = frame.id + 10;
            if (!auto_detect_board(frame))
                return false;
            geom_from_auto_ = true;
        }
        if (!geom_.valid)
            return false;

        if (!calibrated_)
        {
            if (!calibrate_from_start_position(frame, flipped))
            {
                // An auto-detected grid that never calibrates may sit on the wrong spot:
                // drop it after 3 s and search again (manual corners are kept).
                if (!calib_failing_)
                {
                    calib_failing_ = true;
                    calib_fail_since_ = now;
                }
                else if (geom_from_auto_ && auto_detect && now - calib_fail_since_ > std::chrono::seconds(3))
                {
                    geom_.valid = false;
                    calib_failing_ = false;
                }
                return false;
            }
            calib_failing_ = false;
        }

        const auto obs = observe_occupancy(frame, flipped);
        if (!obs)
            return false;

        // Check if current board already matches the frame
        const OccupancyGrid current_occ = board.occupancy();
        int cur_diff = 0;
        for (int i = 0; i < 64; ++i)
        {
            if (current_occ[static_cast<size_t>(i)] != (*obs)[static_cast<size_t>(i)])
                ++cur_diff;
        }
        if (cur_diff == 0)
        {
            candidate_.reset();
            candidate_streak_ = 0;
            clear_stuck();
            return false;
        }

        // Find how the picture is reached: from the tracked board, or - if a wrong move was
        // accepted earlier - from an earlier board. The most exact explanation wins; on equal fit the
        // one that keeps more of the confirmed game wins. Rewriting history must never be preferred
        // just because it needs fewer plies: when a piece moves twice (Bc1-g5 ... f6, Bg5-e3) the
        // rewrite "it was Bc1-e3 all along" fits the picture as well, but leaves the wrong side to move.
        std::optional<Plan> plan;
        int plan_err = 65;
        const int frame_history = std::min(static_cast<int>(history_.size()), kFrameHistory);
        for (int k = 0; k <= frame_history; ++k)
        {
            const Board &start = (k == 0) ? board : history_[history_.size() - static_cast<size_t>(k)];
            auto ex = explain_observation(start, *obs);
            if (!ex)
                continue;
            if (ex->err < plan_err) // k ascends: on a tie the smaller take-back stays
            {
                plan_err = ex->err;
                plan = Plan{k, std::move(ex->moves), *obs, ex->err};
            }
        }
        if (!plan)
        {
            candidate_.reset();
            candidate_streak_ = 0;
            return try_resync(*obs, board, flipped, now);
        }

        clear_stuck();

        // "Take back k plies and replay the same k plies" changes nothing: the picture is just the
        // current position with some noise on it. Don't confirm a no-op as a move.
        if (plan->revert > 0 && static_cast<int>(plan->moves.size()) == plan->revert)
        {
            Board result = history_[history_.size() - static_cast<size_t>(plan->revert)];
            for (const Move &m : plan->moves)
                result.make_move(m, false);
            if (result.fen() == board.fen())
            {
                candidate_.reset();
                candidate_streak_ = 0;
                return false;
            }
        }

        if (candidate_ && *candidate_ == *plan)
        {
            ++candidate_streak_;
        }
        else
        {
            candidate_ = std::move(plan);
            candidate_streak_ = 1;
            candidate_since_ = now;
        }

        // Pieces in flight (animation) or held while dragging can look like a real move for a moment:
        // the same picture must hold for 2+ checks and a minimum time. Taking a move back needs longer.
        // A plan that leaves noisy squares unexplained, or takes moves back, must hold longer: those are
        // the cases where a passing overlay (promotion chooser, highlight, animation) can fool us.
        const auto min_stable = (candidate_->revert > 0 || candidate_->err > 0) ? std::chrono::milliseconds(700)
                                                                                : std::chrono::milliseconds(250);
        if (candidate_streak_ < 2 || now - candidate_since_ < min_stable)
            return false;

        // Before accepting an explanation that ignores noisy squares, look for one that fits exactly
        // with more plies or by replacing an earlier move: the noise may really be a missed move.
        if (candidate_->err > 0)
        {
            const ExactSearch ex = exact_search(candidate_->observed, board);
            if (ex.plan)
            {
                log("exact explanation found instead of one with " + std::to_string(candidate_->err) +
                    " noisy squares");
                candidate_ = ex.plan;
            }
        }

        {
            std::string line = "move:";
            if (candidate_->revert > 0)
                line += " take back " + std::to_string(candidate_->revert) + " ply,";
            for (const Move &m : candidate_->moves)
                line += " " + m.to_uci();
            if (candidate_->err > 0)
                line += "  (" + std::to_string(candidate_->err) + " noisy squares ignored)";
            log(line);
        }
        apply_plan(*candidate_, board);
        candidate_.reset();
        candidate_streak_ = 0;
        return true;
    }

    // ---------------------------------------------------------------------------------------------
    // Resync
    // ---------------------------------------------------------------------------------------------

    namespace
    {
        constexpr int kResyncMaxPlies = 4;
        constexpr long kResyncNodeBudget = 300000;  // per start position and depth
        constexpr long kResyncTotalBudget = 900000; // per resync attempt (well under a second)
        // One ply changes at most 4 squares of the occupancy (castling; normal moves change 2).
        constexpr int kMaxSquaresPerPly = 4;

        // Board part of the FEN plus side to move: identifies the position for ambiguity checks.
        std::string placement_key(const Board &b)
        {
            const std::string f = b.fen();
            const size_t s1 = f.find(' ');
            return s1 == std::string::npos ? f : f.substr(0, s1 + 2);
        }

        // A piece that moves away and later straight back (Nb1-a3 ... Na3-b1) inside one short search
        // is almost always filler that only fixes up the side to move: not a believable explanation.
        bool has_round_trip(const std::vector<Move> &line)
        {
            for (size_t i = 0; i < line.size(); ++i)
                for (size_t j = i + 1; j < line.size(); ++j)
                    if (line[j].from == line[i].to && line[j].to == line[i].from)
                        return true;
            return false;
        }

        struct DeepSearch
        {
            const OccupancyGrid &obs;
            long budget = kResyncNodeBudget;
            std::vector<Move> line;
            std::vector<Move> found_line;
            std::string found_key;
            bool ambiguous = false;

            // Depth-first search for move sequences of exactly `left` plies that end in `obs`.
            void run(const Board &b, int left)
            {
                if (ambiguous || budget <= 0)
                    return;
                const int diff = occupancy_error(b.occupancy(), obs);
                if (left == 0)
                {
                    if (diff != 0 || has_round_trip(line))
                        return;
                    const std::string key = placement_key(b);
                    if (found_line.empty())
                    {
                        found_line = line;
                        found_key = key;
                    }
                    else if (key != found_key)
                    {
                        ambiguous = true; // two different positions look the same: don't guess
                    }
                    return;
                }
                if (diff > left * kMaxSquaresPerPly)
                    return;
                for (const Move &m : b.legal_moves())
                {
                    if (--budget <= 0)
                        return;
                    Board next = b;
                    next.make_move(m, false);
                    line.push_back(m);
                    run(next, left - 1);
                    line.pop_back();
                }
            }
        };

        OccupancyGrid swap_colours(OccupancyGrid g)
        {
            for (auto &v : g)
                v = v == 1 ? 2 : v == 2 ? 1 : 0;
            return g;
        }
    } // namespace

    void BoardTracker::clear_stuck()
    {
        stuck_obs_.reset();
        resync_tried_ = false;
        lost_ = false;
    }

    BoardTracker::ExactSearch BoardTracker::exact_search(const OccupancyGrid &obs, const Board &board) const
    {
        // Shortest move sequence that ends exactly in the picture. Missed moves (continuing from the
        // tracked board) are tried first; only then the boards before the last confirmed steps, so a
        // misread move can be replaced. Short searches process_frame already does are skipped.
        ExactSearch out;
        long total_budget = kResyncTotalBudget;
        const int hist = static_cast<int>(history_.size());
        for (int pass = 0; pass < 2; ++pass)
        for (int depth = 1; depth <= kResyncMaxPlies && total_budget > 0; ++depth)
        {
            for (int k = pass == 0 ? 0 : 1; k <= (pass == 0 ? 0 : hist) && total_budget > 0; ++k)
            {
                if (depth <= 2 && k <= kFrameHistory)
                    continue;
                const Board &from = (k == 0) ? board : history_[history_.size() - static_cast<size_t>(k)];
                DeepSearch search{obs};
                search.budget = std::min(kResyncNodeBudget, total_budget);
                const long given = search.budget;
                search.run(from, depth);
                total_budget -= given - std::max(0L, search.budget);
                if (search.ambiguous)
                {
                    out.ambiguous = true;
                    continue;
                }
                if (!search.found_line.empty())
                {
                    out.plan = Plan{k, search.found_line, obs, 0};
                    return out;
                }
            }
        }
        out.budget_out = total_budget <= 0;
        return out;
    }

    void BoardTracker::apply_plan(const Plan &plan, Board &board)
    {
        for (int k = 0; k < plan.revert && !history_.empty(); ++k)
        {
            board = history_.back();
            history_.pop_back();
        }
        for (const Move &m : plan.moves)
        {
            history_.push_back(board);
            board.make_move(m, false);
        }
        if (history_.size() > kMaxHistory)
            history_.erase(history_.begin(), history_.end() - static_cast<std::ptrdiff_t>(kMaxHistory));
    }

    bool BoardTracker::try_resync(const OccupancyGrid &obs, Board &board, bool &flipped,
                                  std::chrono::steady_clock::time_point now)
    {
        // Wait until the unexplained picture is stable (not an animation, a hovering piece or a
        // page that is still loading), then try once per distinct picture.
        if (!stuck_obs_ || *stuck_obs_ != obs)
        {
            stuck_obs_ = obs;
            stuck_since_ = now;
            resync_tried_ = false;
            return false;
        }
        if (resync_tried_ || now - stuck_since_ < std::chrono::milliseconds(800))
            return false;
        resync_tried_ = true;

        const OccupancyGrid start = Board{}.occupancy();

        // A new game in the starting position.
        if (obs == start)
        {
            board.reset();
            history_.clear();
            lost_ = false;
            log("resync: new game recognised (starting position)");
            return true;
        }
        // A new game with the colours the other way round (White now at the top).
        if (auto_orient_ && obs == swap_colours(start))
        {
            flipped = !flipped;
            board.reset();
            history_.clear();
            lost_ = false;
            log(std::string("resync: new game with ") + (flipped ? "Black" : "White") + " at the bottom");
            return true;
        }

        // Missed moves, or a wrong move accepted earlier: look for an exact explanation.
        const ExactSearch ex = exact_search(obs, board);
        if (ex.plan)
        {
            std::string line = "resync: ";
            if (ex.plan->revert > 0)
                line += "took back " + std::to_string(ex.plan->revert) + " ply, then ";
            line += "caught up " + std::to_string(ex.plan->moves.size()) + " plies:";
            for (const Move &m : ex.plan->moves)
                line += " " + m.to_uci();
            apply_plan(*ex.plan, board);
            lost_ = false;
            log(line);
            return true;
        }
        if (ex.ambiguous)
            log("resync: several different positions fit the picture, not guessing");
        if (ex.budget_out)
            log("resync: search budget used up");

        if (!lost_)
        {
            static constexpr const char *kWhat[3] = {"empty", "white", "black"};
            const OccupancyGrid tracked = board.occupancy();
            std::string squares;
            for (int sq = 0; sq < 64; ++sq)
            {
                const auto i = static_cast<size_t>(sq);
                if (tracked[i] != obs[i])
                    squares += " " + sq_to_string(sq) + "(seen " + kWhat[obs[i]] + ", expected " + kWhat[tracked[i]] + ")";
            }
            log("tracking lost: picture differs from the tracked game on " +
                std::to_string(occupancy_error(tracked, obs)) + " squares:" + squares + " | tracked FEN " + board.fen());
        }
        lost_ = true;
        return false;
    }

} // namespace co
