#pragma once

#ifndef NOMINMAX
#define NOMINMAX  // keep <windows.h> min/max macros from breaking std::min/std::max
#endif
#include <windows.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "capture.h"
#include "overlay.h"

namespace co
{

    struct UiState
    {
        // Capture status
        std::vector<WindowInfo> windows;
        int selected = -1;
        bool capture_running = false;
        uint64_t frames = 0;
        float fps = 0.0f;
        int frame_w = 0, frame_h = 0;
        std::string status;
        bool hotkeys_ok = true;
        std::string last_window_title; // remembered between runs
        bool resume_capture = true;    // start capturing the remembered window on launch
        char window_filter[128] = "";
        std::string snapshot_dir;      // where snapshots are saved

        // Board & tracking state
        bool auto_detect = true;
        bool board_flipped = false;
        bool play_as_black = false;
        bool auto_color = true; // detect own colour (= colour at the bottom) from the starting position
        bool board_detected = false;
        bool board_calibrated = false;
        bool tracking_lost = false; // picture no longer matches the tracked game
        std::string calib_issue; // why calibration is not done yet (from BoardTracker)
        std::string current_fen;
        std::string eval_text;
        std::string best_move_text;
        bool eval_valid = false; // eval_* belong to current_fen
        float eval_pawns = 0.0f; // White-perspective evaluation in pawns
        int eval_mate = 0;       // White-perspective mate distance (0 = none)
        int eval_depth = 0;
        bool white_to_move = true;
        bool my_turn = true;

        // Game record (move list of the tracked game)
        std::vector<std::string> san_moves;
        int first_move_number = 1;
        bool record_starts_black = false;
        std::string pgn;
        std::string movetext;

        // Manual 4-corner calibration wizard state
        bool calibrating_corners = false;
        int calib_step = 0;
        std::array<PointF, 4> manual_corners{};

        // UCI Engine settings
        char engine_path[512] = "stockfish.exe";
        int strength_mode = 0;
        int elo = 1500;
        int depth = 12;
        int movetime_ms = 250;
        int threads = 1;
        int hash_mb = 64;
        bool engine_running = false;
        bool engine_auto_found = false; // engine_path came from find_stockfish()
        std::string engine_name;
        bool analysis_paused = false; // engine keeps running but gets no new positions
        bool engine_crashed = false;

        // Overlay display toggles
        bool overlay_visible = true;
        bool show_best_arrow = true;
        bool show_second_arrow = true;
        bool show_threat_arrow = true;
        bool show_board_grid = false;
        float overlay_opacity = 1.0f;
        bool show_eval_badge = true;

        // Window behaviour
        bool always_on_top = false;

        // One-shot requests from the UI
        bool req_refresh = false;
        bool req_start = false;
        bool req_stop = false;
        bool req_snapshot = false;
        bool req_open_snapshots = false;
        bool req_open_app_folder = false;

        bool req_reset_game = false;
        bool req_recalibrate_board = false;
        bool req_start_manual_calib = false;

        bool req_engine_start = false;
        bool req_engine_stop = false;
        bool req_engine_apply = false;
        bool req_engine_find = false;
        bool req_save_settings = false;
        bool req_reset_settings = false;
    };

    class SettingsWindow
    {
    public:
        SettingsWindow();
        ~SettingsWindow();
        SettingsWindow(const SettingsWindow &) = delete;
        SettingsWindow &operator=(const SettingsWindow &) = delete;

        bool create(HINSTANCE instance);
        bool alive() const;
        void render(UiState &ui);
        HWND hwnd() const;
        std::wstring error() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

    std::string to_utf8(const std::wstring &w);
    std::wstring from_utf8(const std::string &s);

} // namespace co
