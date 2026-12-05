// Read-only screen capture via Windows.Graphics.Capture (port of capture.py / monitors.py).
//
// Captures one *source window* (default) or a whole monitor into a CPU-side BGRA buffer.
// Window capture never contains other windows, so our own overlay can't feed back into
// recognition, and the overlay never has to be hidden from capture (it stays visible in screenshots and recordings).
#pragma once

#ifndef NOMINMAX
#define NOMINMAX  // keep <windows.h> min/max macros from breaking std::min/std::max
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace co {

struct Frame {
    int width = 0;
    int height = 0;
    int stride = 0;              // bytes per row (= width * 4)
    std::vector<uint8_t> bgra;   // top-down, B G R A
    uint64_t id = 0;             // increases with every captured frame
};

struct WindowInfo {
    HWND hwnd = nullptr;
    std::wstring title;
};

// Visible top-level windows with a title (candidates for capture), excluding this process.
std::vector<WindowInfo> list_capturable_windows();

// Screen rectangle that a window capture frame covers (DWM extended frame bounds).
bool window_frame_bounds(HWND hwnd, RECT& out);

class Capture {
public:
    Capture();
    ~Capture();
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    bool start_window(HWND hwnd);
    bool start_monitor(HMONITOR monitor);
    void stop();

    bool running() const;
    bool source_closed() const;   // captured window was closed
    uint64_t frame_count() const;

    // Copies the newest frame into `out` if its id is greater than `newer_than`.
    bool latest(Frame& out, uint64_t newer_than = 0) const;

    std::wstring error() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Writes a frame as a 32-bit BMP (debug / calibration snapshots).
bool save_bmp(const Frame& frame, const std::wstring& path);

}  // namespace co
