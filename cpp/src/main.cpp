// Chess Overlay (C++ port) - complete local passive analyzer & overlay wiring.
//
// Read-only screen capture (Windows.Graphics.Capture) -> 8x8 board detection & occupancy tracking
// -> legal move state machine -> local UCI engine -> transparent click-through Direct2D overlay.
//
// Command line (all optional):
//   --window <text>     start capturing the first window whose title contains <text>
//   --engine <path>     path to local UCI engine binary (default: Stockfish found next to the exe)
//   --snapshot <file>   save the first captured frame as BMP
//   --seconds <n>       quit after n seconds (smoke tests)

#ifndef NOMINMAX
#define NOMINMAX  // keep <windows.h> min/max macros from breaking std::min/std::max
#endif
#include <windows.h>
#include <shellapi.h>
#include <share.h>

#include <winrt/base.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <cwctype>
#include <string>

#include "app_settings.h"
#include "capture.h"
#include "chess.h"
#include "game_record.h"
#include "overlay.h"
#include "settings_window.h"
#include "uci_engine.h"
#include "vision.h"

using namespace co;
using Clock = std::chrono::steady_clock;

namespace
{

    constexpr int kHotkeyToggle = 1;
    constexpr int kHotkeyQuit = 2;
    constexpr int kHotkeyReset = 3;
    constexpr int kHotkeyPause = 4;

    // "2026-12-05_14-03-27" (for snapshot file names)
    std::wstring timestamp()
    {
        const std::time_t t = std::time(nullptr);
        std::tm tm{};
        wchar_t buf[32] = L"snapshot";
        if (localtime_s(&tm, &t) == 0)
            std::wcsftime(buf, 32, L"%Y-%m-%d_%H-%M-%S", &tm);
        return buf;
    }

    // Engine move as SAN ("Nf3") when it is legal in `pos`, else as UCI ("g1f3").
    std::string move_name(const Board &pos, const Move &m)
    {
        for (const Move &legal : pos.legal_moves())
            if (legal == m)
                return to_san(pos, m);
        return m.to_uci();
    }

    std::wstring lower(std::wstring s)
    {
        for (auto &c : s)
            c = static_cast<wchar_t>(std::towlower(c));
        return s;
    }

    int find_window(const std::vector<WindowInfo> &wins, const std::wstring &needle)
    {
        const std::wstring n = lower(needle);
        for (size_t i = 0; i < wins.size(); ++i)
            if (lower(wins[i].title).find(n) != std::wstring::npos)
                return static_cast<int>(i);
        return -1;
    }

    EngineConfig build_engine_config(const UiState &ui)
    {
        EngineConfig cfg;
        cfg.command = from_utf8(ui.engine_path);
        cfg.mode = static_cast<StrengthMode>(std::clamp(ui.strength_mode, 0, 2));
        cfg.elo = ui.elo;
        cfg.depth = ui.depth;
        cfg.movetime_ms = ui.movetime_ms;
        cfg.threads = ui.threads;
        cfg.hash_mb = ui.hash_mb;
        cfg.multipv = 2;
        return cfg;
    }

    void error_box(const std::wstring &text)
    {
        MessageBoxW(nullptr, text.c_str(), L"Chess Overlay", MB_OK | MB_ICONERROR);
    }

    // Puts an auto-detected Stockfish path into the UI state. Returns false if none was found.
    bool apply_found_engine(UiState &ui)
    {
        const std::wstring found = find_stockfish();
        if (found.empty())
            return false;
        std::snprintf(ui.engine_path, sizeof(ui.engine_path), "%s", to_utf8(found).c_str());
        ui.engine_auto_found = true;
        return true;
    }

    std::string format_eval(const AnalysisResult &res, ColorSide side_to_move)
    {
        // Convert engine side-to-move score into standard White-perspective display
        const int sign = (side_to_move == ColorSide::White) ? 1 : -1;
        if (res.mate_in != 0)
        {
            const int m = res.mate_in * sign;
            return (m > 0 ? "+M" : "-M") + std::to_string(std::abs(m));
        }
        const double pawns = (res.score_cp * sign) / 100.0;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%+.2f", pawns);
        return buf;
    }

    Scene build_scene(const UiState &ui, const BoardGeometry &geom, const Board &board, const AnalysisResult &res)
    {
        Scene s;
        s.opacity = ui.overlay_opacity;

        if (!geom.valid)
            return s;

        float min_x = 0, min_y = 0, max_x = 0, max_y = 0;
        geom.bounds(min_x, min_y, max_x, max_y);
        const float board_sz = std::max(64.0f, std::min(max_x - min_x, max_y - min_y));
        const float sq_sz = board_sz / 8.0f;

        // Optional debug / alignment grid
        if (ui.show_board_grid)
        {
            for (int sq = 0; sq < 64; ++sq)
            {
                if (((sq_file(sq) + sq_rank(sq)) % 2) == 1)
                {
                    s.polys.push_back({geom.square_quad(sq, ui.board_flipped), {0.2f, 0.8f, 1.0f, 0.14f}});
                }
            }
        }

        // Highlight calibrated corner markers during manual 4-corner setup
        if (ui.calibrating_corners)
        {
            for (int i = 0; i < ui.calib_step; ++i)
            {
                const PointF c = ui.manual_corners[static_cast<size_t>(i)];
                const float r = 8.0f;
                s.polys.push_back({{{c.x - r, c.y - r}, {c.x + r, c.y - r}, {c.x + r, c.y + r}, {c.x - r, c.y + r}},
                                   kGreen});
            }
        }

        const ColorSide my_side = ui.play_as_black ? ColorSide::Black : ColorSide::White;
        const bool my_turn = (board.turn() == my_side);

        // Draw move arrows when analysis matches current FEN and is ready
        if (res.ready && res.fen == board.fen() && !ui.analysis_paused && !ui.tracking_lost)
        {
            if (my_turn)
            {
                if (ui.show_second_arrow && res.second_move && res.second_move->valid())
                {
                    const PointF a = geom.square_center(res.second_move->from, ui.board_flipped);
                    const PointF b = geom.square_center(res.second_move->to, ui.board_flipped);
                    s.arrows.push_back({a, b, std::max(5.0f, sq_sz * 0.15f), kBlue});
                }
                if (ui.show_best_arrow && res.best_move && res.best_move->valid())
                {
                    const PointF a = geom.square_center(res.best_move->from, ui.board_flipped);
                    const PointF b = geom.square_center(res.best_move->to, ui.board_flipped);
                    s.arrows.push_back({a, b, std::max(7.0f, sq_sz * 0.22f), kGreen});

                    // Subtle destination square highlight
                    s.polys.push_back({geom.square_quad(res.best_move->to, ui.board_flipped),
                                       {46 / 255.f, 204 / 255.f, 64 / 255.f, 0.22f}});
                }
            }
            else if (ui.show_threat_arrow && res.best_move && res.best_move->valid())
            {
                // Opponent's turn: the engine's best move *is* the opponent's threat.
                // (res.threat_move would be the ponder move, i.e. our own reply to it.)
                const PointF a = geom.square_center(res.best_move->from, ui.board_flipped);
                const PointF b = geom.square_center(res.best_move->to, ui.board_flipped);
                s.arrows.push_back({a, b, std::max(6.0f, sq_sz * 0.18f), kRed});
            }

            // Evaluation badge at top-left of the board
            if (ui.show_eval_badge && !ui.eval_text.empty())
            {
                std::wstring badge = from_utf8(ui.eval_text);
                if (my_turn && !ui.best_move_text.empty())
                {
                    badge += L"  [" + from_utf8(ui.best_move_text) + L"]";
                }
                s.texts.push_back({{min_x + 6.0f, std::max(4.0f, min_y - 26.0f)},
                                   badge,
                                   std::max(13.0f, sq_sz * 0.24f)});
            }
        }

        return s;
    }

} // namespace

int wmain(int argc, wchar_t **argv)
{
    std::wstring want_window, snapshot_path, want_engine;
    double max_seconds = 0;
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring a = argv[i];
        if (a == L"--window" && i + 1 < argc)
            want_window = argv[++i];
        else if (a == L"--engine" && i + 1 < argc)
            want_engine = argv[++i];
        else if (a == L"--snapshot" && i + 1 < argc)
            snapshot_path = argv[++i];
        else if (a == L"--seconds" && i + 1 < argc)
            max_seconds = _wtof(argv[++i]);
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    HINSTANCE inst = GetModuleHandleW(nullptr);

    Overlay overlay;
    SettingsWindow settings;
    if (!overlay.create(inst))
    {
        error_box(L"Could not create the overlay window:\n" + overlay.error());
        return 1;
    }
    if (!settings.create(inst))
    {
        error_box(settings.error());
        return 1;
    }

    // ---- Settings: defaults, then the saved file, then command line ----
    UiState ui;
    apply_found_engine(ui);
    WindowRect win_rect;
    const bool had_settings = load_settings(ui, win_rect);
    apply_window_rect(settings.hwnd(), win_rect);
    if (!want_engine.empty())
    {
        std::snprintf(ui.engine_path, sizeof(ui.engine_path), "%s", to_utf8(want_engine).c_str());
        ui.engine_auto_found = false;
    }
    const std::wstring snapshot_dir = app_dir() + L"\\snapshots";
    ui.snapshot_dir = to_utf8(snapshot_dir);

    ui.hotkeys_ok = RegisterHotKey(nullptr, kHotkeyToggle, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, 'O') &&
                    RegisterHotKey(nullptr, kHotkeyQuit, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, 'Q') &&
                    RegisterHotKey(nullptr, kHotkeyReset, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, 'R') &&
                    RegisterHotKey(nullptr, kHotkeyPause, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, 'P');

    ui.windows = list_capturable_windows();
    ui.status = had_settings ? "Choose a window, start capturing and show the starting position."
                             : "Welcome! Choose the window with the chess board, start capturing and show the "
                               "starting position.";

    Capture capture;
    Board board;
    BoardTracker tracker;
    UciEngine engine;
    GameRecord record;

    // Tracking log next to the exe (overwritten on every start): helps to find out why tracking broke.
    FILE *log_file = nullptr;
    // Shared for reading, so the log can be opened while the program runs.
    log_file = _wfsopen((app_dir() + L"\\chess_overlay.log").c_str(), L"w", _SH_DENYWR);
    const auto log_t0 = Clock::now();
    auto write_log = [&](const std::string &line) {
        if (!log_file)
            return;
        const double t = std::chrono::duration<double>(Clock::now() - log_t0).count();
        std::fprintf(log_file, "[%9.2f] %s\n", t, line.c_str());
        std::fflush(log_file);
    };
    tracker.set_logger(write_log);

    // Auto-start the local engine (found next to the exe / in PATH, or given with --engine)
    bool engine_wanted = false; // the user expects the engine to be running (crash detection)
    if (engine.start(build_engine_config(ui)))
    {
        ui.engine_running = engine_wanted = true;
        ui.engine_name = engine.engine_name();
        engine.analyze(board.fen());
    }
    else if (!ui.engine_auto_found && want_engine.empty())
    {
        ui.status = "No Stockfish engine found. Put stockfish.exe in the same folder as chess_overlay.exe "
                    "or choose it in the \"Engine\" tab.";
    }

    HWND target = nullptr;
    Frame frame;
    uint64_t last_id = 0, fps_base_count = 0;
    bool snapshot_pending = !snapshot_path.empty();
    const auto t_start = Clock::now();
    auto fps_t = t_start;
    auto last_vision_t = t_start;
    bool prev_lbutton = false;
    bool prev_paused = false;
    std::string last_analyzed_fen;
    std::string last_record_fen;

    // Window to capture right away: --window, else the remembered one.
    if (!want_window.empty())
    {
        ui.selected = find_window(ui.windows, want_window);
        if (ui.selected < 0)
            ui.status = "No window title contains \"" + to_utf8(want_window) + "\".";
        else
            ui.req_start = true;
    }
    else if (ui.resume_capture && !ui.last_window_title.empty())
    {
        const std::wstring title = from_utf8(ui.last_window_title);
        for (size_t i = 0; i < ui.windows.size(); ++i)
            if (ui.windows[i].title == title)
                ui.selected = static_cast<int>(i);
        if (ui.selected < 0)
            ui.selected = find_window(ui.windows, title);
        if (ui.selected >= 0)
            ui.req_start = true;
    }

    bool quit = false;
    while (!quit)
    {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
                quit = true;
            if (msg.message == WM_HOTKEY)
            {
                if (msg.wParam == kHotkeyToggle)
                    ui.overlay_visible = !ui.overlay_visible;
                if (msg.wParam == kHotkeyQuit)
                    quit = true;
                if (msg.wParam == kHotkeyReset)
                    ui.req_reset_game = true;
                if (msg.wParam == kHotkeyPause)
                    ui.analysis_paused = !ui.analysis_paused;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!settings.alive())
            quit = true;
        if (quit)
            break;
        win_rect = get_window_rect(settings.hwnd()); // remembered for the settings file

        // ---- 1. Handle UI requests ----
        if (ui.req_refresh)
        {
            ui.req_refresh = false;
            const HWND keep = (ui.selected >= 0) ? ui.windows[static_cast<size_t>(ui.selected)].hwnd : nullptr;
            ui.windows = list_capturable_windows();
            ui.selected = -1;
            for (size_t i = 0; i < ui.windows.size(); ++i)
                if (ui.windows[i].hwnd == keep)
                    ui.selected = static_cast<int>(i);
        }
        if (ui.req_start)
        {
            ui.req_start = false;
            if (ui.selected >= 0 && ui.selected < static_cast<int>(ui.windows.size()))
            {
                const WindowInfo &w = ui.windows[static_cast<size_t>(ui.selected)];
                target = w.hwnd;
                if (capture.start_window(target))
                {
                    ui.status = "Capturing: " + to_utf8(w.title);
                    write_log("capture started: " + to_utf8(w.title));
                    ui.last_window_title = to_utf8(w.title);
                    last_id = fps_base_count = 0;
                    fps_t = Clock::now();
                    tracker.clear_calibration();
                    board.reset();
                    record.reset(board);
                    last_analyzed_fen.clear();
                }
                else
                {
                    ui.status = to_utf8(capture.error());
                    target = nullptr;
                }
            }
        }
        if (ui.req_stop)
        {
            ui.req_stop = false;
            capture.stop();
            target = nullptr;
            ui.status = "Capture stopped.";
            write_log("capture stopped");
        }
        if (target && capture.source_closed())
        {
            capture.stop();
            target = nullptr;
            ui.status = "The captured window was closed.";
            write_log("captured window closed");
        }

        if (ui.req_reset_game)
        {
            ui.req_reset_game = false;
            board.reset();
            tracker.reset_game();
            record.reset(board);
            last_analyzed_fen.clear();
            ui.status = "New game: back to the starting position.";
            write_log("new game (button / hotkey)");
        }
        if (ui.req_recalibrate_board)
        {
            ui.req_recalibrate_board = false;
            tracker.clear_calibration();
            last_analyzed_fen.clear();
            ui.status = "Looking for the board again.";
            write_log("find board again (button)");
        }
        if (ui.req_start_manual_calib)
        {
            ui.req_start_manual_calib = false;
            ui.calibrating_corners = true;
            ui.calib_step = 0;
            ui.auto_detect = false;
            ui.status = "Click the 4 outer corners of the board: top-left, top-right, bottom-right, bottom-left.";
        }

        if (ui.req_engine_start)
        {
            ui.req_engine_start = false;
            ui.engine_crashed = false;
            if (engine.start(build_engine_config(ui)))
            {
                ui.engine_running = engine_wanted = true;
                ui.engine_name = engine.engine_name();
                last_analyzed_fen.clear();
                ui.status = "Engine started: " + ui.engine_name;
            }
            else
            {
                ui.engine_running = engine_wanted = false;
                ui.status = to_utf8(engine.last_error());
            }
        }
        if (ui.req_engine_stop)
        {
            ui.req_engine_stop = false;
            engine.stop();
            ui.engine_running = engine_wanted = false;
            ui.status = "Engine stopped.";
        }
        if (ui.req_engine_find)
        {
            ui.req_engine_find = false;
            ui.status = apply_found_engine(ui) ? "Found Stockfish: " + std::string(ui.engine_path)
                                               : "No Stockfish found next to the program, in its subfolders or in PATH.";
        }
        if (ui.req_engine_apply)
        {
            ui.req_engine_apply = false;
            engine.update_config(build_engine_config(ui));
            last_analyzed_fen.clear();
            ui.status = "Engine options applied.";
        }

        if (ui.req_save_settings)
        {
            ui.req_save_settings = false;
            save_settings(ui, win_rect);
            ui.status = "Settings saved to " + to_utf8(settings_path());
        }
        if (ui.req_reset_settings)
        {
            ui.req_reset_settings = false;
            reset_to_defaults(ui);
            apply_found_engine(ui);
            save_settings(ui, win_rect);
            ui.status = "Settings reset to defaults.";
        }
        if (ui.req_open_snapshots)
        {
            ui.req_open_snapshots = false;
            CreateDirectoryW(snapshot_dir.c_str(), nullptr);
            ShellExecuteW(nullptr, L"open", snapshot_dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        if (ui.req_open_app_folder)
        {
            ui.req_open_app_folder = false;
            ShellExecuteW(nullptr, L"open", app_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        if (prev_paused != ui.analysis_paused)
        {
            prev_paused = ui.analysis_paused;
            last_analyzed_fen.clear(); // analyse the current position again after resuming
            ui.status = ui.analysis_paused ? "Analysis paused (Ctrl+Shift+P to resume)." : "Analysis resumed.";
        }

        // ---- 2. Overlay bounds & manual corner click polling ----
        RECT bounds{};
        const bool on_screen = target && !IsIconic(target) && window_frame_bounds(target, bounds);

        if (ui.calibrating_corners && on_screen)
        {
            if (GetAsyncKeyState(VK_ESCAPE) & 0x8000)
            {
                ui.calibrating_corners = false;
                ui.status = "Manual calibration cancelled.";
            }
            else
            {
                const bool lbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
                if (lbtn && !prev_lbutton)
                {
                    POINT pt{};
                    if (GetCursorPos(&pt) && PtInRect(&bounds, pt))
                    {
                        ui.manual_corners[static_cast<size_t>(ui.calib_step)] = {
                            static_cast<float>(pt.x - bounds.left),
                            static_cast<float>(pt.y - bounds.top),
                        };
                        ++ui.calib_step;
                        if (ui.calib_step >= 4)
                        {
                            ui.calibrating_corners = false;
                            tracker.set_manual_corners(ui.manual_corners);
                            board.reset();
                            record.reset(board);
                            last_analyzed_fen.clear();
                            ui.status = "4 corners saved. Now show the starting position.";
                            write_log("manual corners set");
                        }
                    }
                }
                prev_lbutton = lbtn;
            }
        }

        // ---- 3. Capture & Vision/Board Tracking ----
        ui.capture_running = capture.running();
        // Windows.Graphics.Capture only delivers a frame when the window content changes. A move is
        // confirmed after 2 consistent checks, so when the screen goes still right after a move we
        // re-check the last frame periodically; otherwise that move would never be confirmed.
        const bool new_frame = capture.latest(frame, last_id);
        const bool idle_recheck = !new_frame && last_id != 0 && !frame.bgra.empty() &&
                                  Clock::now() - last_vision_t >= std::chrono::milliseconds(150);
        if (new_frame)
        {
            last_id = frame.id;
            ui.frame_w = frame.width;
            ui.frame_h = frame.height;

            if (snapshot_pending && save_bmp(frame, snapshot_path))
            {
                snapshot_pending = false;
            }
        }
        // While the left button is held inside the captured window a piece is probably being dragged:
        // its in-between pictures must not be taken as a move. (Read-only key state, no input sent.)
        bool dragging = false;
        if (on_screen && (GetAsyncKeyState(VK_LBUTTON) & 0x8000))
        {
            POINT pt{};
            dragging = GetCursorPos(&pt) && PtInRect(&bounds, pt);
        }
        if ((new_frame || idle_recheck) && !ui.calibrating_corners && !dragging)
        {
            last_vision_t = Clock::now();
            tracker.set_auto_orientation(ui.auto_color);
            const bool was_calibrated = tracker.is_calibrated();
            const bool was_flipped = ui.board_flipped;
            const bool move_detected = tracker.process_frame(frame, board, ui.board_flipped, ui.auto_detect);
            if (ui.auto_color && was_calibrated && ui.board_flipped != was_flipped)
            {
                // Resync saw a new game with the colours swapped.
                ui.play_as_black = ui.board_flipped;
                last_analyzed_fen.clear();
            }
            if (tracker.is_calibrated() && !was_calibrated)
            {
                record.reset(board);
                if (ui.auto_color)
                {
                    // Just calibrated: the colour at the bottom of the screen is the one being played.
                    ui.play_as_black = ui.board_flipped;
                    last_analyzed_fen.clear();
                    ui.status = ui.play_as_black ? "Board calibrated - you play Black (detected automatically)."
                                                 : "Board calibrated - you play White (detected automatically).";
                }
                else
                {
                    ui.status = "Board calibrated.";
                }
            }
            if (move_detected)
            {
                record.sync(board);
                const auto &moves = record.san_moves();
                ui.status = moves.empty() ? "Position updated." : "Move recognised: " + moves.back();
            }
        }

        ui.frames = capture.frame_count();
        if (const double dt = std::chrono::duration<double>(Clock::now() - fps_t).count(); dt >= 1.0)
        {
            ui.fps = static_cast<float>((ui.frames - fps_base_count) / dt);
            fps_base_count = ui.frames;
            fps_t = Clock::now();
        }
        if (ui.req_snapshot)
        {
            ui.req_snapshot = false;
            CreateDirectoryW(snapshot_dir.c_str(), nullptr);
            const std::wstring path = snapshot_dir + L"\\snapshot_" + timestamp() + L".bmp";
            ui.status = save_bmp(frame, path) ? "Snapshot saved: " + to_utf8(path) : "Saving the snapshot failed.";
        }

        // ---- 4. Game record & UCI engine ----
        ui.board_detected = tracker.geometry().valid;
        ui.board_calibrated = tracker.is_calibrated();
        ui.calib_issue = tracker.calibration_issue();
        if (tracker.tracking_lost() && !ui.tracking_lost)
            ui.status = "Lost track of the game (moves were missed). Keep playing - it catches up by itself "
                        "when it can - or press New game (Ctrl+Shift+R).";
        ui.tracking_lost = tracker.tracking_lost();
        ui.current_fen = board.fen();

        if (ui.current_fen != last_record_fen)
        {
            last_record_fen = ui.current_fen;
            record.sync(board);
            ui.san_moves = record.san_moves();
            ui.first_move_number = record.first_move_number();
            ui.record_starts_black = record.starts_with_black();
            ui.movetext = record.movetext();
            ui.pgn = record.pgn();
        }

        ui.engine_running = engine.running();
        if (engine_wanted && !ui.engine_running)
        {
            engine_wanted = false;
            ui.engine_crashed = true;
            ui.status = "The engine stopped unexpectedly.";
            write_log("engine stopped unexpectedly");
        }

        if (ui.engine_running && !ui.analysis_paused && ui.board_calibrated && ui.current_fen != last_analyzed_fen)
        {
            last_analyzed_fen = ui.current_fen;
            engine.analyze(ui.current_fen);
        }

        ui.white_to_move = board.turn() == ColorSide::White;
        ui.my_turn = board.turn() == (ui.play_as_black ? ColorSide::Black : ColorSide::White);

        AnalysisResult res;
        ui.eval_valid = false;
        if (ui.engine_running)
        {
            res = engine.latest_result();
            if (res.fen == ui.current_fen && (res.ready || res.depth > 0))
            {
                const int sign = ui.white_to_move ? 1 : -1;
                ui.eval_valid = true;
                ui.eval_pawns = static_cast<float>(res.score_cp * sign) / 100.0f;
                ui.eval_mate = res.mate_in * sign;
                ui.eval_depth = res.depth;
                ui.eval_text = format_eval(res, board.turn());
                ui.best_move_text = res.best_move ? move_name(board, *res.best_move) : "...";
            }
        }

        // ---- 5. Render Transparent Overlay & Settings UI ----
        overlay.set_visible(ui.overlay_visible && on_screen && ui.capture_running);
        if (on_screen)
            overlay.set_bounds(bounds);
        overlay.set_scene(build_scene(ui, tracker.geometry(), board, res));

        settings.render(ui);

        if (max_seconds > 0 && std::chrono::duration<double>(Clock::now() - t_start).count() >= max_seconds)
            quit = true;
    }

    save_settings(ui, win_rect);
    if (log_file)
    {
        std::fclose(log_file);
        log_file = nullptr;
    }
    engine.stop();
    capture.stop();
    UnregisterHotKey(nullptr, kHotkeyToggle);
    UnregisterHotKey(nullptr, kHotkeyQuit);
    UnregisterHotKey(nullptr, kHotkeyReset);
    UnregisterHotKey(nullptr, kHotkeyPause);
    return 0;
}
