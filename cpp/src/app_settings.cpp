#include "app_settings.h"

#include <algorithm>
#include <cstdio>

namespace co
{

    namespace
    {
        constexpr wchar_t kSec[] = L"settings";

        int get_int(const wchar_t *key, int def, int lo, int hi)
        {
            return std::clamp(static_cast<int>(GetPrivateProfileIntW(kSec, key, def, settings_path().c_str())), lo, hi);
        }
        bool get_bool(const wchar_t *key, bool def) { return get_int(key, def ? 1 : 0, 0, 1) != 0; }
        std::string get_str(const wchar_t *key)
        {
            wchar_t buf[1024]{};
            GetPrivateProfileStringW(kSec, key, L"", buf, 1024, settings_path().c_str());
            return to_utf8(buf);
        }

        void put(const wchar_t *key, const std::wstring &v)
        {
            WritePrivateProfileStringW(kSec, key, v.c_str(), settings_path().c_str());
        }
        void put_int(const wchar_t *key, int v) { put(key, std::to_wstring(v)); }
        void put_str(const wchar_t *key, const std::string &v)
        {
            // Quote so leading/trailing spaces survive the INI parser.
            put(key, L"\"" + from_utf8(v) + L"\"");
        }

        bool file_exists(const std::wstring &p)
        {
            const DWORD a = GetFileAttributesW(p.c_str());
            return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
        }
    } // namespace

    std::wstring app_dir()
    {
        std::wstring buf(MAX_PATH, L'\0');
        for (;;)
        {
            const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
            if (n == 0)
                return L".";
            if (n < buf.size())
            {
                buf.resize(n);
                break;
            }
            buf.resize(buf.size() * 2);
        }
        const size_t slash = buf.find_last_of(L"\\/");
        return slash == std::wstring::npos ? L"." : buf.substr(0, slash);
    }

    std::wstring settings_path() { return app_dir() + L"\\chess_overlay.ini"; }

    bool load_settings(UiState &ui, WindowRect &win)
    {
        if (!file_exists(settings_path()))
            return false;

        // Engine: a manually chosen engine is kept if it still exists; otherwise auto-detect.
        const std::string engine = get_str(L"engine_path");
        if (!get_bool(L"engine_auto", true) && !engine.empty() && file_exists(from_utf8(engine)))
        {
            std::snprintf(ui.engine_path, sizeof(ui.engine_path), "%s", engine.c_str());
            ui.engine_auto_found = false;
        }
        ui.strength_mode = get_int(L"strength_mode", ui.strength_mode, 0, 2);
        ui.elo = get_int(L"elo", ui.elo, 800, 2850);
        ui.depth = get_int(L"depth", ui.depth, 1, 28);
        ui.movetime_ms = get_int(L"movetime_ms", ui.movetime_ms, 50, 3000);
        ui.threads = get_int(L"threads", ui.threads, 1, 16);
        ui.hash_mb = get_int(L"hash_mb", ui.hash_mb, 16, 1024);

        ui.auto_detect = get_bool(L"auto_detect", ui.auto_detect);
        ui.auto_color = get_bool(L"auto_color", ui.auto_color);
        ui.play_as_black = get_bool(L"play_as_black", ui.play_as_black);
        ui.board_flipped = get_bool(L"board_flipped", ui.board_flipped);

        ui.overlay_visible = get_bool(L"overlay_visible", ui.overlay_visible);
        ui.show_best_arrow = get_bool(L"show_best_arrow", ui.show_best_arrow);
        ui.show_second_arrow = get_bool(L"show_second_arrow", ui.show_second_arrow);
        ui.show_threat_arrow = get_bool(L"show_threat_arrow", ui.show_threat_arrow);
        ui.show_board_grid = get_bool(L"show_board_grid", ui.show_board_grid);
        ui.show_eval_badge = get_bool(L"show_eval_badge", ui.show_eval_badge);
        ui.overlay_opacity = get_int(L"overlay_opacity_pct", 100, 15, 100) / 100.0f;

        ui.always_on_top = get_bool(L"always_on_top", ui.always_on_top);
        ui.resume_capture = get_bool(L"resume_capture", ui.resume_capture);
        ui.last_window_title = get_str(L"last_window_title");

        win.x = get_int(L"win_x", 0, -32000, 32000);
        win.y = get_int(L"win_y", 0, -32000, 32000);
        win.w = get_int(L"win_w", 0, 0, 10000);
        win.h = get_int(L"win_h", 0, 0, 10000);
        win.maximized = get_bool(L"win_max", false);
        win.valid = win.w > 0 && win.h > 0;
        return true;
    }

    void save_settings(const UiState &ui, const WindowRect &win)
    {
        put_int(L"engine_auto", ui.engine_auto_found ? 1 : 0);
        put_str(L"engine_path", ui.engine_auto_found ? std::string() : std::string(ui.engine_path));
        put_int(L"strength_mode", ui.strength_mode);
        put_int(L"elo", ui.elo);
        put_int(L"depth", ui.depth);
        put_int(L"movetime_ms", ui.movetime_ms);
        put_int(L"threads", ui.threads);
        put_int(L"hash_mb", ui.hash_mb);

        put_int(L"auto_detect", ui.auto_detect);
        put_int(L"auto_color", ui.auto_color);
        put_int(L"play_as_black", ui.play_as_black);
        put_int(L"board_flipped", ui.board_flipped);

        put_int(L"overlay_visible", ui.overlay_visible);
        put_int(L"show_best_arrow", ui.show_best_arrow);
        put_int(L"show_second_arrow", ui.show_second_arrow);
        put_int(L"show_threat_arrow", ui.show_threat_arrow);
        put_int(L"show_board_grid", ui.show_board_grid);
        put_int(L"show_eval_badge", ui.show_eval_badge);
        put_int(L"overlay_opacity_pct", static_cast<int>(ui.overlay_opacity * 100.0f + 0.5f));

        put_int(L"always_on_top", ui.always_on_top);
        put_int(L"resume_capture", ui.resume_capture);
        put_str(L"last_window_title", ui.last_window_title);

        if (win.valid)
        {
            put_int(L"win_x", win.x);
            put_int(L"win_y", win.y);
            put_int(L"win_w", win.w);
            put_int(L"win_h", win.h);
            put_int(L"win_max", win.maximized);
        }
    }

    WindowRect get_window_rect(HWND hwnd)
    {
        WindowRect r;
        WINDOWPLACEMENT wp{sizeof(wp)};
        if (!hwnd || !GetWindowPlacement(hwnd, &wp))
            return r;
        const RECT &n = wp.rcNormalPosition;
        r.x = n.left;
        r.y = n.top;
        r.w = n.right - n.left;
        r.h = n.bottom - n.top;
        r.maximized = wp.showCmd == SW_SHOWMAXIMIZED;
        r.valid = r.w > 0 && r.h > 0;
        return r;
    }

    void apply_window_rect(HWND hwnd, const WindowRect &r)
    {
        if (!hwnd || !r.valid)
            return;
        // Only restore if the title bar would still be on a connected monitor.
        const RECT title{r.x + 20, r.y, r.x + r.w - 20, r.y + 30};
        if (!MonitorFromRect(&title, MONITOR_DEFAULTTONULL))
            return;
        WINDOWPLACEMENT wp{sizeof(wp)};
        GetWindowPlacement(hwnd, &wp);
        wp.rcNormalPosition = {r.x, r.y, r.x + r.w, r.y + r.h};
        wp.showCmd = r.maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        SetWindowPlacement(hwnd, &wp);
    }

} // namespace co

namespace co
{
    void reset_to_defaults(UiState &ui)
    {
        const UiState d;
        std::snprintf(ui.engine_path, sizeof(ui.engine_path), "%s", d.engine_path);
        ui.engine_auto_found = d.engine_auto_found;
        ui.strength_mode = d.strength_mode;
        ui.elo = d.elo;
        ui.depth = d.depth;
        ui.movetime_ms = d.movetime_ms;
        ui.threads = d.threads;
        ui.hash_mb = d.hash_mb;
        ui.auto_detect = d.auto_detect;
        ui.auto_color = d.auto_color;
        ui.play_as_black = d.play_as_black;
        ui.board_flipped = d.board_flipped;
        ui.overlay_visible = d.overlay_visible;
        ui.show_best_arrow = d.show_best_arrow;
        ui.show_second_arrow = d.show_second_arrow;
        ui.show_threat_arrow = d.show_threat_arrow;
        ui.show_board_grid = d.show_board_grid;
        ui.show_eval_badge = d.show_eval_badge;
        ui.overlay_opacity = d.overlay_opacity;
        ui.always_on_top = d.always_on_top;
        ui.resume_capture = d.resume_capture;
    }
} // namespace co
