// Persists the user's settings in chess_overlay.ini next to the executable (portable: no registry,
// no AppData), so engine choice, strength, overlay toggles, window position and the last captured
// window survive a restart.
#pragma once

#include <string>

#include "settings_window.h"

namespace co
{

    struct WindowRect
    {
        int x = 0, y = 0, w = 0, h = 0;
        bool maximized = false;
        bool valid = false;
    };

    // Directory of chess_overlay.exe (no trailing backslash).
    std::wstring app_dir();
    std::wstring settings_path();

    // Loads saved values into `ui` / `win`. Returns false when there is no settings file yet.
    bool load_settings(UiState &ui, WindowRect &win);
    void save_settings(const UiState &ui, const WindowRect &win);
    // Puts every saved setting back to its default (runtime state such as the capture is kept).
    void reset_to_defaults(UiState &ui);

    // Current restore position of a top-level window, and putting it back (only if still on a monitor).
    WindowRect get_window_rect(HWND hwnd);
    void apply_window_rect(HWND hwnd, const WindowRect &r);

} // namespace co
