// Board geometry, automatic 8x8 grid detection, and piece occupancy classification
// (C++ port of geometry.py, autodetect.py, occupancy.py, and tracker.py — zero external deps).
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <functional>

#include "capture.h"
#include "chess.h"
#include "overlay.h"

namespace co
{

    struct BoardGeometry
    {
        // 4 outer corners of the 8x8 grid in screen/frame pixels:
        // [0] = top-left, [1] = top-right, [2] = bottom-right, [3] = bottom-left
        std::array<PointF, 4> corners{};
        bool valid = false;

        // Maps normalized board coordinates (u, v in [0, 1]) to pixel coordinates
        PointF uv_to_px(float u, float v) const;

        // Returns the center pixel of square `sq` (0..63), respecting `flipped`
        PointF square_center(int sq, bool flipped) const;

        // Returns the 4 corner pixels of square `sq` (for highlight polygons)
        std::vector<PointF> square_quad(int sq, bool flipped) const;

        // Axis-aligned bounding box of the board
        void bounds(float &min_x, float &min_y, float &max_x, float &max_y) const;
    };

    struct RGBColor
    {
        float r = 0, g = 0, b = 0;
    };

    class BoardTracker
    {
    public:
        BoardTracker();

        void reset_game();
        void clear_calibration();

        // Manually set the 4 outer corners (TL, TR, BR, BL)
        void set_manual_corners(const std::array<PointF, 4> &corners);

        // Attempts to locate an 8x8 checkerboard automatically in `frame`
        bool auto_detect_board(const Frame &frame);

        // Calibrates empty light/dark square colors and piece colors from the starting position
        // With auto orientation on, `flipped` is corrected when White turns out to sit at the top.
        bool calibrate_from_start_position(const Frame &frame, bool &flipped);

        // Detect which colour sits at the bottom when calibrating (default: on)
        void set_auto_orientation(bool on) { auto_orient_ = on; }

        // Classifies all 64 squares in `frame` into 0 (empty), 1 (White), 2 (Black)
        std::optional<OccupancyGrid> observe_occupancy(const Frame &frame, bool flipped) const;

        // Processes a frame: detects/calibrates if needed, matches legal moves, updates `board`.
        // Returns true if the board state changed (a move was confirmed or a wrong one taken back).
        // `now` is only passed explicitly by tests.
        // With auto orientation on, `flipped` is set from the starting position (White pieces are the
        // brighter ones): true when Black sits at the bottom of the screen.
        bool process_frame(const Frame &frame, Board &board, bool &flipped, bool auto_detect,
                           std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

        const BoardGeometry &geometry() const { return geom_; }
        bool is_calibrated() const { return calibrated_; }
        // Why the last calibration attempt failed (empty when calibrated or not yet tried)
        const std::string &calibration_issue() const { return calib_issue_; }

        // True while the picture cannot be explained from the tracked game (moves were missed and
        // automatic resync found no unique way to catch up). Arrows would be wrong then.
        bool tracking_lost() const { return lost_; }

        // Receives a line for every tracking decision (calibration, moves, resyncs) for the log file.
        void set_logger(std::function<void(const std::string &)> fn) { log_ = std::move(fn); }

    private:
        BoardGeometry geom_;
        bool calibrated_ = false;
        std::string calib_issue_;
        bool geom_from_auto_ = false; // geometry came from auto_detect_board (not the 4 clicked corners)
        bool auto_orient_ = true;
        std::chrono::steady_clock::time_point calib_fail_since_{};
        bool calib_failing_ = false;
        uint64_t next_detect_frame_ = 0; // throttles auto_detect_board while no board is found

        // Learned baseline colors for empty squares (light vs dark) and piece signatures
        RGBColor light_empty_{238.f, 238.f, 210.f};
        RGBColor dark_empty_{118.f, 150.f, 86.f};
        float white_luma_ = 240.f;
        float black_luma_ = 45.f;

        // Colour references: the look of all 32 pieces of the starting position, labelled with their
        // colour. A square's piece colour is that of its nearest references (a white bishop is
        // compared with the white bishops seen at calibration, not with an average brightness).
        struct ColourRef
        {
            float lo = 0, mid = 0, hi = 0;
            uint8_t colour = 1; // 1 = White, 2 = Black
        };
        std::vector<ColourRef> colour_refs_;

        // How the observed picture is reached from the tracked board: first take back `revert`
        // confirmed steps (a wrong earlier guess), then play `moves` (1 or 2 plies).
        struct Plan
        {
            int revert = 0;
            std::vector<Move> moves;
            OccupancyGrid observed{};
            int err = 0; // squares the plan leaves unexplained (noise)
            bool operator==(const Plan &) const = default;
        };

        // Debounce: the same plan must hold for 2+ checks AND a minimum time (animations, dragging)
        std::optional<Plan> candidate_;
        int candidate_streak_ = 0;
        std::chrono::steady_clock::time_point candidate_since_{};

        // Boards before each confirmed step, newest last, so a wrong guess can be taken back
        std::vector<Board> history_;
        static constexpr size_t kMaxHistory = 8; // boards kept (resync may replace this many plies)
        static constexpr int kFrameHistory = 4;  // steps back tried on every check (each costs a two-ply search)

        // Resync: when the same unexplained picture holds for a while, look further ahead (up to 4
        // plies) or recognise a new game; otherwise report the tracking as lost.
        std::optional<OccupancyGrid> stuck_obs_;
        std::chrono::steady_clock::time_point stuck_since_{};
        bool resync_tried_ = false;
        bool lost_ = false;
        std::function<void(const std::string &)> log_;
        bool try_resync(const OccupancyGrid &obs, Board &board, bool &flipped,
                        std::chrono::steady_clock::time_point now);
        void clear_stuck();

        struct ExactSearch
        {
            std::optional<Plan> plan; // exact explanation (revert k plies, then play moves)
            bool ambiguous = false;    // different positions fit the picture
            bool budget_out = false;
        };
        ExactSearch exact_search(const OccupancyGrid &obs, const Board &board) const;
        void apply_plan(const Plan &plan, Board &board);
        void log(const std::string &line) const
        {
            if (log_)
                log_(line);
        }

        // A square counts as occupied when at least this many of its 49 centre samples differ from its background
        static constexpr int kMinPieceHits = 4;
        // Hits needed to count a square as occupied after calibration (learned from the smallest piece)
        int piece_hit_threshold_ = kMinPieceHits;

        struct SquareLook
        {
            int hits = 0;           // centre samples that differ from the square's own background
            float piece_luma = 0.f; // median luma of those samples
            float luma_lo = 0.f;    // 25th percentile luma of the piece samples
            float luma_hi = 0.f;    // 75th percentile
        };
        SquareLook inspect_square(const Frame &frame, int sq, bool flipped) const;
        uint8_t classify_colour(const SquareLook &look) const;

        RGBColor sample_square_border(const Frame &frame, int sq, bool flipped) const;
        RGBColor sample_square_center(const Frame &frame, int sq, bool flipped, float &out_variance) const;
    };

} // namespace co
